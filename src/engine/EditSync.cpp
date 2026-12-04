#include "engine/EditSync.h"

#include "core/notes/NotesSyntax.h"
#include "core/units/Units.h"

#include <tracktion_graph/tracktion_graph.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>
#include <stdexcept>

namespace hocket::engine
{
namespace
{
    // How often, with loop off, playback checks whether it has reached the end.
    constexpr int endCheckIntervalMs = 5;

    // How often what has played is sampled from the playhead (EditSync::sampleProgress).
    constexpr int progressIntervalMs = 50;

    juce::String juceString (const std::string& utf8)
    {
        return juce::String::fromUTF8 (utf8.data(), static_cast<int> (utf8.size()));
    }

    // Hocket counts ticks, 960 per quarter note; Tracktion counts beats, and
    // its beats are quarter notes, since the Edit's time signature stays at
    // Tracktion's 4/4 whatever the song's is (see the constructor). Its BPM is
    // quarter notes per minute, as Hocket's is (SPEC §4.4).
    tracktion::BeatPosition beatPosition (notes::Ticks ticks)
    {
        return tracktion::BeatPosition::fromBeats (static_cast<double> (ticks) / static_cast<double> (notes::ticksPerQuarterNote));
    }

    tracktion::BeatDuration beatDuration (notes::Ticks ticks)
    {
        return tracktion::BeatDuration::fromBeats (static_cast<double> (ticks) / static_cast<double> (notes::ticksPerQuarterNote));
    }

    tracktion::Plugin::Ptr createDevice (tracktion::Edit& edit, const project::Device& device, KitLibrary* kits)
    {
        switch (device.type)
        {
            // 4OSC stands in for Hocket's synth until Milestone 4 (SPEC §8.1),
            // trimmed so one note at v127 peaks at about -12 dBFS, as the
            // bundled kits' kicks do (Lee, 2026-11-20). Untrimmed, its one
            // note peaks at about 0 dBFS, and a five-note chord at +10.6 to
            // +13.5 dBFS (RenderTests.cpp, "hocket:synth's level").
            case project::DeviceType::synth:
            {
                auto plugin = edit.getPluginCache().createNewPlugin (tracktion::FourOscPlugin::xmlTypeName, {});

                // The parameter itself, which the audio reads, and its stored
                // value with it; setting only the stored value reaches the
                // parameter later, through a listener.
                if (auto* fourOsc = dynamic_cast<tracktion::FourOscPlugin*> (plugin.get()))
                    fourOsc->masterLevel->setParameter (-12.0f, juce::sendNotificationSync);

                return plugin;
            }

            // Hocket's own (SPEC §8.1), with its kit loading on the library's thread.
            case project::DeviceType::drumSampler:
            {
                auto sampler = DrumSamplerPlugin::create (edit);
                sampler->setKit (kits, device.kit);
                return sampler;
            }
        }

        return {};
    }

    // A track's mix (SPEC §4.4) as each channel's gain. Hocket's pan is a
    // balance control: the near channel stays at the track's volume, and the
    // far one goes down linearly in gain, to (1 - |pan| / 100) of it, so at
    // L50 the right channel is at half. A track that shouldn't be heard
    // (muted, or another is soloed) gets no gain, so the gain stage's 15 ms
    // ramp fades it out and back in.
    StereoGain mixGains (const project::Track& track, bool audible)
    {
        if (! audible)
            return { 0.0f, 0.0f };

        const auto volume = std::pow (10.0, track.volume / 20.0); // -inf dB is 0
        const auto far = volume * (1.0 - static_cast<double> (std::abs (track.pan)) / static_cast<double> (units::maxPan));
        return { static_cast<float> (track.pan > 0 ? far : volume), static_cast<float> (track.pan < 0 ? far : volume) };
    }

    // Where the clip plays, in the Edit's beats: from its start to its end, or
    // to `endBy` if that comes first (EditSync::clipsEndBy). LoopingMidiNode
    // ends the notes sounding at a clip's end and plays nothing after it.
    tracktion::BeatRange clipBeats (const project::Project& project, const project::Clip& clip, std::optional<notes::Ticks> endBy)
    {
        const auto end = hocket::project::clipEnd (project, clip);
        return { beatPosition (clip.start), beatPosition (endBy ? std::min (end, *endBy) : end) };
    }

    // Puts the Tracktion clip where the model's is, in time at the Edit's tempo.
    void placeClip (tracktion::MidiClip& target, const project::Project& project, const project::Clip& clip, std::optional<notes::Ticks> endBy)
    {
        target.setPosition ({ target.edit.tempoSequence.toTime (clipBeats (project, clip, endBy)) });
    }

    // Makes the Tracktion clip match the model's: position, length and notes,
    // but for those `held` (EditSync::heldNotes).
    void writeClip (tracktion::MidiClip& target, const project::Project& project, const project::Clip& clip, std::optional<notes::Ticks> endBy,
                    const std::vector<EditSync::HeldNote>* held)
    {
        placeClip (target, project, clip, endBy);

        // Undo is Hocket's job (SPEC §3.3), so no UndoManager. Notes that run past
        // the clip end are cut off there by Tracktion, as SPEC §5.4 says, and
        // so are those past `endBy`.
        auto& sequence = target.getSequence();
        sequence.clear (nullptr);

        for (const auto& note : hocket::project::notesOf (project, clip).notes)
            if (held == nullptr || std::ranges::find (*held, EditSync::HeldNote { note.start, note.pitch }) == held->end())
                sequence.addNote (note.pitch, beatPosition (note.start), beatDuration (note.length), note.velocity, 0, nullptr);
    }

    // How far the playhead may move between working out which notes it may
    // land inside and the graph having them left out: Tracktion building its
    // graph once, and a block, with room to spare. Notes held back that it
    // didn't land inside are put back a block or two later, before they start.
    constexpr double aheadSeconds = 0.25;

    // How often, while anything waits for a block to play, EditSync looks
    // whether one has (catchUp).
    constexpr int gateIntervalMs = 1;

    // How long after bringing changes in has thrown it tries again
    // (EditSync::bringInLine).
    constexpr int retryIntervalMs = 100;

    // While playing, no block for this long (or four blocks' length, if
    // that's longer) means none are coming for now, so the gate looks this
    // often (scheduleGate); and none for stallSeconds means audio isn't
    // reaching the device (audioStalledFor).
    constexpr auto noBlocksAfter = std::chrono::milliseconds (100);
    constexpr int noBlocksGateIntervalMs = 50;
    constexpr double stallSeconds = 2.0;
}

//==============================================================================
// Holds JUCE's audio callback lock for its scope, timing the hold for
// longestAudioLockHold. Reading the clock, once after taking it and once
// before letting it go, is all this adds while it's held.
class EditSync::AudioLock
{
public:
    explicit AudioLock (EditSync& owner) : sync (owner), lock (owner.audioCallbackLock())
    {
        lock.enter();
        start = std::chrono::steady_clock::now();
    }

    ~AudioLock()
    {
        const auto hold = std::chrono::steady_clock::now() - start;
        lock.exit();
        sync.longestLockHold = std::max (sync.longestLockHold, hold);
    }

    AudioLock (const AudioLock&) = delete;
    AudioLock& operator= (const AudioLock&) = delete;

private:
    EditSync& sync;
    juce::CriticalSection& lock;
    std::chrono::steady_clock::time_point start;
};

//==============================================================================
EditSync::EditSync (tracktion::Engine& engine, commands::CommandBus& commandBus, KitLibrary* kits) : bus (commandBus), kitLibrary (kits)
{
    const auto& project = bus.project();
    GainStagePlugin::registerWith (engine);
    DrumSamplerPlugin::registerWith (engine);
    auto state = tracktion::createEmptyEdit (engine);

    tracktionEdit = tracktion::Edit::createEdit ({
        .engine = engine,
        .editState = state,
        .editProjectItemID = tracktion::ProjectItemID::fromProperty (state, tracktion::IDs::projectID),
        .role = tracktion::Edit::forEditing,
        .numUndoLevelsToStore = 0,
        .numAudioTracks = 0, // made here, by ID
        // Tracktion's default is -3 dB. At 0 dB, a track at "0dB" and "C"
        // reaches a render exactly as its instrument made it (SPEC §4.4).
        .defaultMasterVolumedB = 0.0f,
    });

    if (tracktionEdit == nullptr)
        throw std::runtime_error ("Tracktion couldn't create an Edit");

    // Tracktion can record a parameter's changes during playback as
    // automation, and then play that back: a volume set while playing would
    // be overridden on the next pass. Its tracks start in read mode, which
    // records nothing, but writing is on by default, and one setting away
    // from recording; Hocket's mix and automation come only from commands.
    tracktionEdit->getAutomationRecordManager().setWritingAutomation (false);

    // The Edit's time signature stays at Tracktion's 4/4, so its beats are
    // quarter notes, and Hocket works out its own bars. A new time signature
    // then moves nothing in time, as SPEC §4.4 has it. Changing the Edit's
    // would make Tracktion's audio thread put the playhead back on the beat it
    // was on, as it does after a tempo change, and that would undo a wrap
    // made in the same instant (updateLoop). Anything that reads the
    // signature or the bar from Tracktion needs the Edit's to be right: a
    // metronome, and from Phase 2 the VST3 plugins it hosts, which take the
    // time signature and bar position from the host. Revisit this before
    // either (PROGRESS.md, Loose ends).
    syncTempo();

    for (const auto& track : project.tracks)
        syncTrack (track.id);

    syncMix();
    clearTracktionUndo();
    listenerId = bus.addListener ([this] (const commands::Change& change) { changed (change); }, [this] { changesDone(); });
    bus.setTransport (this);
}

EditSync::~EditSync()
{
    bus.setTransport (nullptr);
    bus.removeListener (listenerId);
}

tracktion::TimeRange EditSync::loopRange() const
{
    return timeOf (commands::playRange (bus.project(), bus.transportSettings()));
}

tracktion::TimeRange EditSync::timeOf (commands::TickRange range) const
{
    return tracktionEdit->tempoSequence.toTime ({ beatPosition (range.start), beatPosition (range.end) });
}

tracktion::TimePosition EditSync::timeOf (notes::Ticks position) const
{
    return tracktionEdit->tempoSequence.toTime (beatPosition (position));
}

//==============================================================================
void EditSync::changed (const commands::Change& change)
{
    // The bus announces a command's changes once all its edits have applied,
    // so each is synced against the finished project, whatever their order.
    // Noted here, and brought into the Edit together (changesDone, catchUp).
    std::visit ([this] (const auto& c)
    {
        using Kind = std::decay_t<decltype (c)>;

        if constexpr (std::is_same_v<Kind, commands::NotesChanged>)
            waiting.files.insert (c.file);
        else if constexpr (std::is_same_v<Kind, commands::TempoChanged>)
            waiting.tempo = true;
        else if constexpr (requires { c.clipId; })
            waiting.clips.insert (c.clipId);
        else if constexpr (std::is_same_v<Kind, commands::TrackAdded> || std::is_same_v<Kind, commands::TrackRemoved>
                           || std::is_same_v<Kind, commands::TrackMoved> || std::is_same_v<Kind, commands::TrackRenamed>
                           || std::is_same_v<Kind, commands::InstrumentChanged>)
            waiting.tracks.insert (c.trackId);

        // A MixChanged is handled in changesDone, with every track's. A time
        // signature moves nothing in time (the constructor says why the
        // Edit's own stays 4/4); the @length it rewrites comes as a
        // NotesChanged, and where the song now ends is handled in
        // changesDone. A drum map changes how clips are written, not what
        // they play.
    }, change);
}

void EditSync::changesDone()
{
    // The mix isn't in the graph: each gain stage takes both gains as one
    // atomic value, so it's set at once, whatever the gate. One track's solo
    // changes whether the others are heard, and so does removing a soloed
    // track, so every track's mix is checked. Only what differs is set; a
    // track that's waiting to be made gets its mix when it is.
    syncMix();

    // Clips added, moved or removed, a new @length or a new time signature
    // can move the end of the song, and the playhead may wrap now, which the
    // bus reports with the command. A loop region, and so clipsEndBy, stays
    // where it is in the music.
    updateLoop (Outside::wrapWhileLooping);
    catchUp();
}

void EditSync::updateLoop (Outside outside)
{
    auto& transport = tracktionEdit->getTransport();
    const auto range = loopRange();
    const auto looping = bus.transportSettings().looping;

    if (transport.getLoopRange() == range && transport.looping.get() == looping)
        return;

    // The transport's timer hands these to the playhead every tenth tick at
    // 50 Hz, so they must agree with what's handed over below.
    transport.setLoopRange (range);
    transport.looping = looping;

    // Until then it plays on past the old end, so hand them over now.
    const auto [playHead, sampleRate] = currentPlayHead();

    if (playHead == nullptr)
        return;

    // When the playhead is now outside what plays (the song ended before it,
    // or a loop region was set elsewhere), it wraps as if the loop had always
    // been this one: the place within it, by remainder, counted from its
    // start. A loop of whole bars keeps the same beat of the bar, and the
    // pulse carries on (Lee's decision, 2026-11-12; SPEC §3.3). Tracktion's
    // own setLoopRange clamps the place to the loop, so the place is set
    // here, while no audio block can start. A new loop region wraps it with
    // loop off too, as the bus has reported (SPEC §3.1); but with loop off,
    // a song that now ends before the playhead has been played to its end,
    // so the playhead plays on from where it is, and timerCallback stops it.
    // What has played so far counts the rest of the pass a wrap ends.
    sampleProgress();

    const auto loop = tracktion::toSamples (range, sampleRate);
    const auto wrap = looping || outside == Outside::wrap;
    const auto loopLength = std::max<std::int64_t> (1, loop.getLength());
    const auto wrapOf = [&loop, loopLength] (std::int64_t at) { return loop.getStart() + juce::negativeAwareModulo (at - loop.getStart(), loopLength); };

    // A wrap is a jump, so Tracktion's players end the notes sounding, and
    // strike those sounding where it lands, part-way through. SPEC §3.3 has
    // a note sound only when the playhead reaches its start (Lee,
    // 2026-11-25), so those are left out of the Edit until the wrap's first
    // block has played. Where it lands depends on where the playhead is when
    // it's made, below, and they must be out of the graph before then: so
    // the notes sounding anywhere it could land in the next moment are left
    // out first, and those not sounding where it does land go back after. A
    // playhead inside the loop now isn't wrapped, unless it reaches the loop's
    // end in the microseconds before the lock: then it strikes them.
    //
    // The jump ends every note the graph has sounding, so the graph built
    // for it may be built over one that hasn't played (the gate, in the
    // class's comment), and what's waiting goes in with it. But for the
    // tempo, which goes in after the jump: the wrap is worked out at the
    // tempo the playhead plays at now.
    HeldByClip taken;
    std::vector<commands::TickRange> wrappedStretches;

    //
    // Should bringing changes in throw, the wrap is made all the same.
    if (wrap && isPlaying() && ! loop.contains (playHead->getPosition()))
    {
        bringInLine ([&]
        {
            const auto changing = waiting.any();
            bringWaitingIn (false);

            const auto now = playHead->getPosition();
            const auto soon = now + static_cast<std::int64_t> (aheadSeconds * sampleRate);
            const auto ticks = [this, sampleRate] (std::int64_t a, std::int64_t b) { return commands::TickRange { ticksAt (a, sampleRate), ticksAt (b, sampleRate) }; };

            // Each stretch the playhead may be in that's outside the loop, wrapped into it.
            const auto holdIn = [&] (commands::TickRange stretch)
            {
                holdNotesSounding (stretch, taken);
                wrappedStretches.push_back (stretch);
            };

            const auto holdWhereWrapped = [&] (std::int64_t from, std::int64_t to)
            {
                if (to - from >= loopLength)
                    return holdIn (ticks (loop.getStart(), loop.getEnd()));

                const auto a = wrapOf (from);
                const auto b = wrapOf (to);

                if (a <= b)
                    return holdIn (ticks (a, b));

                holdIn (ticks (a, loop.getEnd()));
                holdIn (ticks (loop.getStart(), b));
            };

            if (now < loop.getStart())
                holdWhereWrapped (now, std::min (soon, loop.getStart() - 1));

            if (soon >= loop.getEnd())
                holdWhereWrapped (std::max (now, loop.getEnd()), soon);

            // Out of the graph before the wrap, with what was waiting.
            if (! taken.empty())
                for (const auto& [clipId, notes] : taken)
                    syncClip (clipId);

            if (changing || ! taken.empty())
                build();
        });
    }

    std::int64_t place = 0;
    std::int64_t wrapped = 0;
    juce::Range<std::int64_t> nextBlock;

    {
        const AudioLock audioLock (*this);
        place = playHead->getPosition();
        nextBlock = playHead->getReferenceSampleRange();
        wrapped = ! wrap || loop.contains (place) ? place : wrapOf (place);

        // The playhead counts its place from where it was last set, by remainder
        // of the loop's length, so the place is set even when it doesn't move:
        // with looping off, so the old loop doesn't clamp it, and before the new
        // loop is on. Not moving, it's set without telling Tracktion's players it
        // jumped, or they'd end the notes sounding and strike them again.
        // Wrapping, it did jump, and they're told: the notes sounding end, and
        // those on at the new place start.
        playHead->setLoopRange (false, loop, false);

        if (wrapped == place)
            playHead->overridePosition (place);
        else
            playHead->setPosition (wrapped);

        if (looping)
            playHead->setLoopRange (true, loop, false);
    }

    // Worked out once the lock is let go: a new tempo map may be built.
    if (wrapped != place)
    {
        const auto landed = ticksAt (wrapped, sampleRate);
        lastWrap = commands::PlayheadWrap { ticksAt (place, sampleRate), landed };

        if (isPlaying())
            noteJump (nextBlock);

        // Those it didn't land inside go back now, with the tempo if it was
        // waiting, in a graph built after the jump, which may be built over
        // the one before it; the rest once a block after the wrap's first
        // has started (settle).
        HeldByClip notThere;
        const auto& project = bus.project();
        constexpr auto never = std::numeric_limits<notes::Ticks>::max();

        for (const auto& [clipId, notes] : taken)
        {
            const auto* clip = hocket::project::findClip (project, clipId);

            if (clip == nullptr)
            {
                notThere[clipId] = notes;
                continue;
            }

            const auto& clipNotes = hocket::project::notesOf (project, *clip).notes;

            for (const auto& note : notes)
            {
                const auto source = std::ranges::find_if (clipNotes, [&note] (const notes::Note& n) { return n.start == note.start && n.pitch == note.pitch; });
                auto soundsThere = false;

                if (source != clipNotes.end())
                {
                    const auto start = clip->start + source->start;
                    const auto end = std::min ({ start + source->length, hocket::project::clipEnd (project, *clip), clipsEndBy.value_or (never) });
                    soundsThere = start < landed && end > landed;
                }

                if (! soundsThere)
                    notThere[clipId].push_back (note);
            }
        }

        const auto count = [] (const auto& byClip)
        {
            std::size_t n = 0;

            for (const auto& [clipId, notes] : byClip)
                n += notes.size();

            return n;
        };

        // Any held from before wait for this wrap's first block too (noteJump).
        if (count (taken) > count (notThere))
            heldStretches.push_back ({ landed, landed });

        const auto changing = ! notThere.empty() || waiting.any();

        bringInLine ([&]
        {
            releaseHeldNotes (notThere);
            bringWaitingIn();

            if (changing)
                build();
        });
    }
    else if (! taken.empty())
    {
        // It didn't wrap after all: the playhead went into the loop while the
        // graph was built, by its start or by the old loop's wrap, within a
        // graph build's length of either. Those taken out stay out until a
        // block has played (settle). With no jump, if the graph before had
        // yet to play, a note-off it was to send is lost: the one way left,
        // and only within those few milliseconds of a loop change.
        heldStretches.insert (heldStretches.end(), wrappedStretches.begin(), wrappedStretches.end());
    }

    if (progress.running)
        takeProgressBaseline();
}

void EditSync::syncTempo()
{
    auto& sequence = tracktionEdit->tempoSequence;
    auto& tempo = *sequence.getTempo (0);
    const auto bpm = bus.project().tempo;

    if (tempo.getBpm() == bpm)
        return;

    // What plays, worked out before taking the lock: finding the song's end
    // looks at every clip. In ticks, so the tempo doesn't change it.
    const auto played = commands::playRange (bus.project(), bus.transportSettings());

    {
        // Tracktion's audio thread reads the Edit's tempo map and the
        // playhead's loop directly, and the playhead counts its place in
        // samples. So the playhead's place and loop change with the tempo,
        // while no audio block can start: the playhead keeps its beat, so its
        // place in the bar, and the loop's new length in samples holds the
        // song. An audio block in between would wrap the place at the old
        // loop's end, or clamp it there. Tracktion takes this lock itself to
        // swap in a new tempo map; this holds it longer: about 30 us as a
        // rule, and the longest of 100 changes 0.2 to 0.7 ms, nearly all of
        // it Tracktion's tempo setting notifying its listeners (step 6,
        // part 5's stress test).
        // CLAUDE.md: the one exception to the no-locks rule.
        //
        // The tempo setting changes under the lock too: once it has, the
        // next call that reads the tempo map (toBeats, toTime) rebuilds the
        // map first, so the beat is read before, and nothing may read the map
        // between the two outside the lock.
        const AudioLock audioLock (*this);
        const auto [playHead, sampleRate] = currentPlayHead();
        const auto beat = playHead != nullptr ? sequence.toBeats (tracktion::TimePosition::fromSamples (playHead->getPosition(), sampleRate))
                                              : tracktion::BeatPosition();

        // Clips move below, by Hocket's positions, not by Tracktion's remap.
        tempo.set (tempo.getStartBeat(), bpm, tempo.getCurve(), false);
        sequence.updateTempoData();

        // Without telling Tracktion's players it jumped, so held notes carry
        // on. Tracktion's audio thread also moves the playhead when it sees
        // the new tempo map, to keep the beat its last block ended on, so it
        // lands here too. The loop first, since the place is clamped to it;
        // with loop off there's none, and timerCallback stops at the end.
        if (playHead != nullptr)
        {
            if (playHead->isLooping())
                playHead->setLoopRange (true, tracktion::toSamples (timeOf (played), sampleRate), false);

            playHead->overridePosition (tracktion::toSamples (sequence.toTime (beat), sampleRate));
        }
    }

    // Clips keep their beats, so they move in time. Tracktion's players keep
    // the notes sounding, since what plays at the playhead's beat is the same.
    const auto& project = bus.project();

    for (const auto& [clipId, clip] : clips)
        if (const auto* source = hocket::project::findClip (project, clipId))
            placeClip (*clip, project, *source, clipsEndBy);

    tracktionEdit->getTransport().setLoopRange (loopRange());
}

std::pair<tracktion::graph::PlayHead*, double> EditSync::currentPlayHead() const
{
    auto* context = tracktionEdit->getTransport().getCurrentPlaybackContext();
    auto* playHead = context != nullptr ? context->getNodePlayHead() : nullptr;
    return { playHead, playHead != nullptr ? context->getSampleRate() : 0.0 };
}

juce::CriticalSection& EditSync::audioCallbackLock() const
{
    return tracktionEdit->engine.getDeviceManager().deviceManager.getAudioCallbackLock();
}

void EditSync::syncTrack (const std::string& trackId)
{
    if (syncFault)
        syncFault (trackId);

    const auto& project = bus.project();
    const auto* source = hocket::project::findTrack (project, trackId);

    if (source == nullptr)
    {
        removeTrack (trackId);
        return;
    }

    auto found = tracks.find (trackId);

    if (found == tracks.end())
    {
        const auto index = static_cast<std::size_t> (source - project.tracks.data());
        auto track = tracktionEdit->insertNewAudioTrack (tracktion::TrackInsertPoint (nullptr, trackBefore (index)), nullptr);

        if (track == nullptr)
            throw std::runtime_error ("Tracktion couldn't add a track for " + trackId);

        // Tracktion gives every track a volume plugin, which can't be taken
        // off. It takes the mix as two parameters, set one after the other,
        // so a block that starts between them would head for a gain neither
        // asks for. So it's left at unity, set once here and never touched
        // again: 0 dB, the centre, and the linear pan law, whose centre is
        // exactly unity (Tracktion's default law lowers it). Hocket's own
        // gain stage, directly before it, plays the mix (syncMix).
        auto* volume = track->getVolumePlugin();

        if (volume == nullptr)
            throw std::runtime_error ("Tracktion added no volume plugin to the track for " + trackId);

        volume->setPanLaw (tracktion::PanLawLinear);
        volume->setVolumeDb (0.0f);
        volume->setPan (0.0f);

        auto gainStage = GainStagePlugin::create (*tracktionEdit);
        track->pluginList.insertPlugin (tracktion::Plugin::Ptr (gainStage), track->pluginList.indexOf (volume), nullptr);
        found = tracks.emplace (trackId, SyncedTrack { track, {}, gainStage }).first;
    }

    found->second.track->setName (juceString (source->name));
    syncDevices (*source, found->second);

    // A track added back by undo brings its clips.
    for (const auto& clip : source->clips)
        if (! clips.contains (clip.id))
            syncClip (clip.id);

    // Clips the Edit has here that the track no longer has: a track removed
    // and added again with the same ID in one command (a project replaced
    // whole, when its type changed) comes as two changes, and neither names
    // its clips. Each goes, or moves to where it is now.
    std::vector<std::string> left;

    for (const auto& [clipId, clip] : clips)
        if (clip->getTrack() == found->second.track.get() && std::ranges::find (source->clips, clipId, &project::Clip::id) == source->clips.end())
            left.push_back (clipId);

    for (const auto& clipId : left)
        syncClip (clipId);

    syncTrackOrder();
}

void EditSync::syncDevices (const project::Track& source, SyncedTrack& synced)
{
    // A device's ID stays with its type, so a plugin is only ever made or
    // removed, but for a drum sampler's kit, which changes on the plugin it
    // has: no graph rebuild, and hits from the old kit ring on.
    for (auto plugin = synced.plugins.begin(); plugin != synced.plugins.end();)
    {
        const auto device = std::ranges::find (source.devices, plugin->first, &project::Device::id);

        // A project replaced whole (a revert) can give an ID another type of
        // device: the plugin goes, and the device's is made below.
        const auto isSampler = dynamic_cast<DrumSamplerPlugin*> (plugin->second.get()) != nullptr;

        if (device != source.devices.end() && isSampler == (device->type == project::DeviceType::drumSampler))
        {
            if (auto* sampler = dynamic_cast<DrumSamplerPlugin*> (plugin->second.get()))
                sampler->setKit (kitLibrary, device->kit);

            ++plugin;
            continue;
        }

        plugin->second->deleteFromParent();
        plugin = synced.plugins.erase (plugin);
    }

    // In signal-chain order, ahead of the gain stage, and of the volume and
    // meter plugins Tracktion puts on every track.
    int index = 0;

    for (const auto& device : source.devices)
    {
        if (synced.plugins.contains (device.id))
        {
            ++index;
            continue;
        }

        if (auto plugin = createDevice (*tracktionEdit, device, kitLibrary))
        {
            synced.track->pluginList.insertPlugin (plugin, index++, nullptr);
            synced.plugins.emplace (device.id, std::move (plugin));
        }
    }
}

void EditSync::syncMix()
{
    const auto& project = bus.project();
    const auto anySoloed = std::ranges::any_of (project.tracks, &project::Track::solo);

    for (const auto& source : project.tracks)
    {
        const auto found = tracks.find (source.id);

        if (found == tracks.end())
            continue; // not made yet

        // While any track is soloed, only soloed tracks are heard, and a muted
        // track is never heard, soloed or not (SPEC §4.4).
        const auto audible = ! source.mute && (! anySoloed || source.solo);
        const auto gains = mixGains (source, audible);
        auto& stage = *found->second.gainStage;

        // Both channels' gains in one atomic store, which the audio thread
        // loads at the start of a block and ramps to.
        if (stage.gains() != gains)
            stage.setGains (gains);
    }
}

void EditSync::syncTrackOrder()
{
    const auto& project = bus.project();
    std::size_t place = 0; // among the Edit's audio tracks

    for (std::size_t i = 0; i < project.tracks.size(); ++i)
    {
        const auto found = tracks.find (project.tracks[i].id);

        if (found == tracks.end())
            continue; // not made yet

        const auto audioTracks = tracktion::getAudioTracks (*tracktionEdit);

        if (place >= static_cast<std::size_t> (audioTracks.size()) || audioTracks[static_cast<int> (place)] != found->second.track.get())
            tracktionEdit->moveTrack (found->second.track, tracktion::TrackInsertPoint (nullptr, trackBefore (i)));

        ++place;
    }
}

tracktion::Track* EditSync::trackBefore (std::size_t index) const
{
    const auto& project = bus.project();

    for (auto i = std::min (index, project.tracks.size()); i-- > 0;)
        if (const auto found = tracks.find (project.tracks[i].id); found != tracks.end())
            return found->second.track.get();

    // The first goes after the Edit's own tracks (tempo, markers and so on), ahead of every audio track.
    tracktion::Track* last = nullptr;

    for (auto* track : tracktion::getTopLevelTracks (*tracktionEdit))
    {
        if (dynamic_cast<tracktion::AudioTrack*> (track) != nullptr)
            break;

        last = track;
    }

    return last;
}

void EditSync::removeTrack (const std::string& trackId)
{
    const auto found = tracks.find (trackId);

    if (found == tracks.end())
        return;

    // Its clips go with it, and their notes with its instrument.
    const tracktion::ClipTrack* track = found->second.track.get();

    for (auto clip = clips.begin(); clip != clips.end();)
    {
        if (clip->second->getTrack() != track)
        {
            ++clip;
            continue;
        }

        held.erase (clip->first);
        clip = clips.erase (clip);
    }

    std::erase_if (ending, [track] (const tracktion::MidiClip::Ptr& clip) { return clip->getTrack() == track; });
    tracktionEdit->deleteTrack (found->second.track.get());
    tracks.erase (found);
}

void EditSync::syncClip (const std::string& clipId)
{
    if (syncFault)
        syncFault (clipId);

    const auto& project = bus.project();
    const hocket::project::Track* sourceTrack = nullptr;
    const auto* source = hocket::project::findClip (project, clipId, &sourceTrack);

    // Gone, or, while a loop region plays once, starting at or after its end.
    if (source == nullptr || (clipsEndBy && source->start >= *clipsEndBy))
    {
        removeClip (clipId);
        return;
    }

    const auto track = tracks.find (sourceTrack->id);

    // Its track isn't in the Edit yet: making it makes its clips.
    if (track == tracks.end())
    {
        syncTrack (sourceTrack->id);
        return;
    }

    auto found = clips.find (clipId);

    // Held notes the clip no longer has are no longer held.
    if (const auto heldHere = held.find (clipId); heldHere != held.end())
    {
        const auto& clipNotes = hocket::project::notesOf (project, *source).notes;
        std::erase_if (heldHere->second, [&clipNotes] (const HeldNote& note)
                       { return std::ranges::none_of (clipNotes, [&note] (const notes::Note& n) { return n.start == note.start && n.pitch == note.pitch; }); });

        if (heldHere->second.empty())
            held.erase (heldHere);
    }

    // Moved: this one goes, and a new one is made in its place. Tracktion's
    // LoopingMidiNode hands a clip's sounding notes to the next graph, so a
    // clip moved in place would keep its note sounding until its new start;
    // a clip removed takes its notes with it, so a moved clip's note ends
    // when it moves (step 5's live tests). A new @length keeps the clip, so a
    // note held across it isn't cut, but for one that cuts the clip short
    // before the playhead, during playback: Tracktion runs a clip's player
    // only until 8 beats past the clip's end (CombiningNode's
    // decayTimeAllowance), so the note the clip had sounding would be ended
    // only when the next pass reached the clip (PR #2's review, finding 1).
    // That's a move too, whatever the distance: the clip goes, emptied where
    // it was, so its player ends the note, and a new one is made, shorter.
    if (found != clips.end())
    {
        const auto movedTrack = found->second->getTrack() != track->second.track.get();
        const auto movedStart = std::abs (found->second->getStartBeat().inBeats() - beatPosition (source->start).inBeats()) > 1.0e-9;

        if (movedTrack || movedStart || cutBehindPlayhead (*found->second, clipBeats (project, *source, clipsEndBy).getEnd()))
        {
            removeClip (clipId);
            found = clips.end();
        }
    }

    if (found == clips.end())
    {
        auto midiClip = track->second.track->insertMIDIClip (juceString (clipId), tracktionEdit->tempoSequence.toTime (clipBeats (project, *source, clipsEndBy)), nullptr);

        if (midiClip == nullptr)
            throw std::runtime_error ("Tracktion couldn't add a clip for " + clipId);

        // A clip that uses a proxy sequence plays through Tracktion's MidiNode,
        // which keeps no note state across graph swaps: when a rewrite changes a
        // note that's sounding, the new graph sends the new note's note-off and
        // nothing ever ends the old one. Without the proxy it plays through
        // LoopingMidiNode, which hands its sounding notes to the next graph and
        // ends the ones the rewrite took away. The proxy only saves CPU on
        // quantisation and groove, which Hocket doesn't use. A Tracktion bug:
        // every Tracktion update checks whether this is still needed
        // (DEPENDENCIES.md, "Updating Tracktion").
        midiClip->setUsesProxy (false);
        found = clips.emplace (clipId, midiClip).first;

        // A clip's player that's new strikes the notes sounding where the
        // playhead is, part-way through; one the graph already has waits for
        // each note's start (SPEC §3.3). So during playback, the notes
        // sounding anywhere the playhead may be before the graph has the clip
        // are left out, and go in once a block has played it (settle).
        if (const auto [playHead, sampleRate] = currentPlayHead(); playHead != nullptr && isPlaying())
        {
            HeldByClip taken;
            const auto ahead = placesAhead (*playHead, sampleRate);

            for (const auto& stretch : ahead)
                holdNotesSounding (stretch, taken, &clipId);

            if (! taken.empty())
                heldStretches.insert (heldStretches.end(), ahead.begin(), ahead.end());
        }
    }

    writeClip (*found->second, project, *source, clipsEndBy, heldIn (clipId));
}

void EditSync::removeClip (const std::string& clipId)
{
    const auto found = clips.find (clipId);

    if (found == clips.end())
        return;

    const auto clip = found->second;
    clips.erase (found);
    held.erase (clipId);

    // During playback its own player ends the notes it has sounding: emptied
    // now, and taken out once a block has played it so (settle).
    if (isPlaying())
    {
        clip->getSequence().clear (nullptr);
        clip->setName (juceString (clipId) + " (ending)");
        ending.push_back (clip);
        return;
    }

    clip->removeFromParent();
}

bool EditSync::cutBehindPlayhead (const tracktion::MidiClip& clip, tracktion::BeatPosition end) const
{
    const auto [playHead, sampleRate] = currentPlayHead();

    if (playHead == nullptr || ! isPlaying())
        return false;

    const auto at = tracktionEdit->tempoSequence.toBeats (tracktion::TimePosition::fromSamples (playHead->getPosition(), sampleRate));
    return end <= at && clip.getEndBeat() > at;
}

const std::vector<EditSync::HeldNote>* EditSync::heldIn (const std::string& clipId) const
{
    const auto found = held.find (clipId);
    return found != held.end() ? &found->second : nullptr;
}

void EditSync::holdNotesSounding (commands::TickRange where, HeldByClip& taken, const std::string* onlyClip)
{
    const auto& project = bus.project();
    constexpr auto never = std::numeric_limits<notes::Ticks>::max();

    for (const auto& track : project.tracks)
    {
        for (const auto& clip : track.clips)
        {
            if ((onlyClip != nullptr && clip.id != *onlyClip) || ! clips.contains (clip.id))
                continue; // not in the Edit: it starts after clipsEndBy

            const auto clipEndsAt = std::min (hocket::project::clipEnd (project, clip), clipsEndBy.value_or (never));
            const auto* already = heldIn (clip.id);
            std::vector<HeldNote> more;

            for (const auto& note : hocket::project::notesOf (project, clip).notes)
            {
                const auto start = clip.start + note.start;
                const auto end = std::min (start + note.length, clipEndsAt);
                const HeldNote which { note.start, note.pitch };

                if (start < where.end && end > where.start && (already == nullptr || std::ranges::find (*already, which) == already->end()))
                    more.push_back (which);
            }

            if (more.empty())
                continue;

            auto& clipHeld = held[clip.id];
            clipHeld.insert (clipHeld.end(), more.begin(), more.end());
            auto& clipTaken = taken[clip.id];
            clipTaken.insert (clipTaken.end(), more.begin(), more.end());
        }
    }
}

std::vector<commands::TickRange> EditSync::placesAhead (tracktion::graph::PlayHead& playHead, double sampleRate) const
{
    const auto now = playHead.getPosition();
    const auto margin = static_cast<std::int64_t> (aheadSeconds * sampleRate);
    const auto ticks = [this, sampleRate] (std::int64_t a, std::int64_t b) { return commands::TickRange { ticksAt (a, sampleRate), ticksAt (b, sampleRate) }; };

    if (! playHead.isLooping())
        return { ticks (now, now + margin) };

    // Within the loop, past its end round to its start.
    const auto loop = playHead.getLoopRange();
    const auto length = std::max<std::int64_t> (1, loop.getLength());

    if (margin >= length)
        return { ticks (loop.getStart(), loop.getEnd()) };

    const auto from = loop.getStart() + juce::negativeAwareModulo (now - loop.getStart(), length);
    const auto to = from + margin;

    if (to <= loop.getEnd())
        return { ticks (from, to) };

    return { ticks (from, loop.getEnd()), ticks (loop.getStart(), loop.getStart() + (to - loop.getEnd())) };
}

void EditSync::releaseHeldNotes (const HeldByClip& notes)
{
    for (const auto& [clipId, released] : notes)
    {
        if (const auto found = held.find (clipId); found != held.end())
        {
            std::erase_if (found->second, [&released] (const HeldNote& note) { return std::ranges::find (released, note) != released.end(); });

            if (found->second.empty())
                held.erase (found);
        }

        if (clips.contains (clipId))
            syncClip (clipId);
    }

    if (held.empty())
        heldStretches.clear();
}

int EditSync::blockSize() const
{
    return std::max (1, tracktionEdit->engine.getDeviceManager().getBlockSize());
}

//==============================================================================
void EditSync::catchUp()
{
    lookForBlocks();

    // Stopped, nothing plays the graph: everything goes in at once.
    if (! isPlaying())
    {
        if (waiting.any() || ! held.empty() || ! ending.empty())
            bringInLine ([this] { settleStopped(); });

        scheduleGate();
        return;
    }

    // Held notes and emptied clips need a block played since: the jump the
    // gate lets changes in after doesn't do for them.
    const auto played = lastBuildHasPlayed();
    const auto settling = played && (! held.empty() || ! ending.empty());

    if (settling || (waiting.any() && mayBuild()))
    {
        bringInLine ([this, settling]
        {
            if (settling)
                settle();

            bringWaitingIn();
            build();
        });
    }

    // Changes the gate holds back, and notes held and clips emptied by the
    // graph just built, which settle once it has played.
    scheduleGate();
}

void EditSync::scheduleGate()
{
    if (! waiting.any() && held.empty() && ending.empty())
    {
        gateTimer.stopTimer();
        return;
    }

    // After a throw, it waits a little before trying again. While no blocks
    // come (the device stopped asking for audio, though the transport plays),
    // the gate stays shut: only blocks coming again, a stop or a seek can let
    // changes in, so it looks less often.
    const auto [playHead, sampleRate] = currentPlayHead();
    const auto fourBlocks = std::chrono::duration<double> (sampleRate > 0.0 ? 4.0 * blockSize() / sampleRate : 0.0);
    const auto noneComing = withoutBlocks() > std::max<std::chrono::duration<double>> (noBlocksAfter, fourBlocks);
    const auto interval = failing ? retryIntervalMs : noneComing ? noBlocksGateIntervalMs : gateIntervalMs;

    if (! gateTimer.isTimerRunning() || gateTimer.getTimerInterval() != interval)
        gateTimer.startTimer (interval);
}

void EditSync::lookForBlocks()
{
    const auto [playHead, sampleRate] = currentPlayHead();
    const auto start = playHead != nullptr ? playHead->getReferenceSampleRange().getStart() : -1;

    if (start != blocksSeen.start)
        blocksSeen = { start, std::chrono::steady_clock::now() };
}

std::chrono::steady_clock::duration EditSync::withoutBlocks() const
{
    const auto [playHead, sampleRate] = currentPlayHead();

    if (playHead == nullptr || ! isPlaying() || blocksSeen.start < 0 || playHead->getReferenceSampleRange().getStart() != blocksSeen.start)
        return {};

    return std::chrono::steady_clock::now() - blocksSeen.at;
}

std::optional<double> EditSync::audioStalledFor() const
{
    const auto seconds = std::chrono::duration<double> (withoutBlocks()).count();

    if (seconds < stallSeconds)
        return {};

    return seconds;
}

template <typename Work>
void EditSync::bringInLine (Work&& work)
{
    try
    {
        work();
        failing = false;
        return;
    }
    catch (const std::exception& error)
    {
        failedToBringIn (error.what());
    }
    catch (...)
    {
        failedToBringIn ("an exception that isn't a std::exception");
    }
}

void EditSync::failedToBringIn (const std::string& why)
{
    // Whatever it left half done, a later pass brings every track and clip
    // the Edit or the model has, the tempo and the clips' ends back in line
    // with the model, which has every change.
    for (const auto& track : bus.project().tracks)
    {
        waiting.tracks.insert (track.id);

        for (const auto& clip : track.clips)
            waiting.clips.insert (clip.id);
    }

    for (const auto& [trackId, track] : tracks)
        waiting.tracks.insert (trackId);

    for (const auto& [clipId, clip] : clips)
        waiting.clips.insert (clipId);

    waiting.tempo = true;
    waiting.clipsEnd = true;

    // Once, not at every try.
    if (! failing && notify)
        notify ("Couldn't bring a change into what plays: " + why + ". The project has it, and Hocket tries again every "
                + juce::String (retryIntervalMs / 1000.0).toStdString() + " s until what plays matches it.");

    failing = true;
    scheduleGate();
}

void EditSync::bringWaitingIn (bool tempo)
{
    auto now = std::exchange (waiting, {});

    if (! tempo && now.tempo)
    {
        waiting.tempo = true;
        now.tempo = false;
    }

    // Each brought in line with the model as it is now, so the order they
    // came in doesn't matter. The clips' ends first, which syncClip follows.
    // The tempo last: syncClip sees a clip moved by comparing its start in
    // beats at the tempo it was placed at, and syncTempo places every clip
    // at the new one, so a move made since wouldn't be seen after it, and
    // the moved clip's note wouldn't end.
    if (now.clipsEnd)
        setClipsEnd (isPlaying() ? playOnceEnd() : std::nullopt);

    for (const auto& trackId : now.tracks)
        syncTrack (trackId);

    for (const auto& clipId : now.clips)
        syncClip (clipId);

    for (const auto& file : now.files)
        syncFile (file);

    if (now.tempo)
        syncTempo();

    syncMix();
}

void EditSync::settle()
{
    // Emptied, and played so, they have no notes to end: the graph without
    // them loses nothing. Each is forgotten once it's out, so one that throws
    // is still here to take out.
    while (! ending.empty())
    {
        ending.back()->removeFromParent();
        ending.pop_back();
    }

    // The graph has the clips they're in, so they wait for their starts.
    releaseHeldNotes (HeldByClip (held));
}

void EditSync::settleStopped()
{
    setClipsEnd ({});
    settle();
    bringWaitingIn();
    build();
}

void EditSync::build()
{
    clearTracktionUndo();
    tracktionEdit->dispatchPendingUpdatesSynchronously();
    jumpedSince = false;

    // The audio thread sets the playhead's reference range at the start of
    // each block, before it takes the newest graph: so the block after the
    // one under way now plays this graph (or a newer one), and has played it
    // whole once the block after that has started.
    const auto [playHead, sampleRate] = currentPlayHead();
    builtUnplayed = playHead != nullptr && isPlaying();

    if (builtUnplayed)
    {
        builtDuring = playHead->getReferenceSampleRange();
        playedFrom = builtDuring.getEnd() + blockSize();
    }
}

bool EditSync::lastBuildHasPlayed() const
{
    const auto [playHead, sampleRate] = currentPlayHead();

    if (! builtUnplayed || playHead == nullptr || ! isPlaying())
        return true;

    // The count starts again only with a new device, which stops playback
    // anyway: not to wait for ever.
    const auto now = playHead->getReferenceSampleRange();
    return now.getStart() >= playedFrom || now.getStart() < builtDuring.getStart();
}

void EditSync::noteJump (juce::Range<std::int64_t> next)
{
    jumpedSince = true;
    builtUnplayed = true;
    builtDuring = next;
    playedFrom = std::max (playedFrom, next.getEnd() + blockSize());
}

void EditSync::syncFile (const std::string& file)
{
    // Every clip linked to the file. A file that left the project has none:
    // its clips' removals come as changes of their own.
    for (const auto* clip : hocket::project::clipsUsing (bus.project(), file))
        syncClip (clip->id);
}

void EditSync::clearTracktionUndo()

{
    // Tracktion's undo is unused (SPEC §3.3), but some of its setters (tempo,
    // clip position) record steps anyway. JUCE can't be told to keep none.
    tracktionEdit->getUndoManager().clearUndoHistory();
}

//==============================================================================
void EditSync::play()
{
    auto& transport = tracktionEdit->getTransport();
    const auto& settings = bus.transportSettings();
    const auto wasPlaying = isPlaying();
    playRequested = true;

    // Play is a jump to where it starts, which strikes the notes sounding
    // there (SPEC §3.1), so notes held back go back first, and what's
    // waiting goes in: the jump ends every note the graph has sounding, so
    // this graph may be built over one that hasn't played (the gate).
    // Stopped, the emptied clips go too; playing, they wait for a block to
    // have played (settle). Should that throw, it plays all the same, and the
    // gate's timer tries again.
    //
    // A loop region played once: its end is followed by more of the song,
    // which mustn't be heard while the stop comes. Before play, which starts
    // with the graph Tracktion has.
    bringInLine ([this, wasPlaying]
    {
        if (wasPlaying)
            releaseHeldNotes (HeldByClip (held));
        else
            settle();

        bringWaitingIn();
        setClipsEnd (playOnceEnd());
        build();
    });

    // A saved change to a user kit in use is heard from now, once it has
    // loaded, without waiting for the library's next look (SPEC §8.4).
    if (kitLibrary != nullptr)
        kitLibrary->checkForChanges();

    // At the tempo just brought in, if it was waiting.
    const auto start = timeOf (commands::startPosition (bus.project(), settings));
    transport.setLoopRange (loopRange());
    transport.looping = settings.looping;
    transport.setPosition (start);
    transport.play (false);

    // Tracktion starts a loop at its start when the place is in its last
    // 0.1 s, and a seek can put it there.
    if (transport.getPosition() != start)
        transport.setPosition (start);

    if (wasPlaying)
        jumpedSince = true;

    // Loop off: play runs to the end, and stops (SPEC §3.1).
    if (! settings.looping)
        startTimer (endCheckIntervalMs);

    // What plays from here is counted from here (SPEC §6.4).
    const auto now = std::chrono::steady_clock::now();
    progress = { true, true, now, now };
    blocksSeen = {}; // counted from the first look after this
    takeProgressBaseline();

    // Tracktion may place the playhead at the start only once play has
    // begun, so that's where it's counted from if it does.
    progress.basePlace = commands::startPosition (bus.project(), settings);
    progressTimer.startTimer (progressIntervalMs);
    catchUp();
}

void EditSync::stop()
{
    sampleProgress();
    progress.running = false;
    progressTimer.stopTimer();

    playRequested = false;
    stopTimer();
    tracktionEdit->getTransport().stop (false, false);

    // Stopped first, so the clips past the region's end, notes held back,
    // and what's waiting come back unheard.
    bringInLine ([this] { settleStopped(); });
    scheduleGate();
}

bool EditSync::isPlaying() const
{
    // Tracktion can stop by itself, e.g. when it rebuilds its device lists.
    return tracktionEdit->getTransport().isPlaying();
}

bool EditSync::stoppedByItself() const
{
    return playRequested && ! isPlaying();
}

notes::Ticks EditSync::playheadPosition() const
{
    const auto [playHead, sampleRate] = currentPlayHead();

    if (playHead == nullptr)
        return commands::startPosition (bus.project(), bus.transportSettings());

    return ticksAt (playHead->getPosition(), sampleRate);
}

notes::Ticks EditSync::ticksAt (std::int64_t samplePosition, double sampleRate) const
{
    const auto beats = tracktionEdit->tempoSequence.toBeats (tracktion::TimePosition::fromSamples (samplePosition, sampleRate));
    return std::max<notes::Ticks> (0, std::llround (beats.inBeats() * static_cast<double> (notes::ticksPerQuarterNote)));
}

void EditSync::jumpTo (notes::Ticks position)
{
    const auto [playHead, sampleRate] = currentPlayHead();

    if (playHead == nullptr)
        return;

    // Played up to here; a jump isn't playing.
    sampleProgress();

    // A jump: Tracktion's players end the notes sounding, and strike those on
    // at the new place (SPEC §3.1), notes held back among them, so those go
    // back first. The jump ends every note the graph has sounding, so this
    // graph may be built over one that hasn't played (the gate), and what's
    // waiting goes in with it. Emptied clips wait for a block to have played
    // (settle). The bus has put the playhead inside what plays, so the loop
    // doesn't clamp it. Should bringing them in throw, it jumps all the same.
    if (waiting.any() || ! held.empty())
    {
        bringInLine ([this]
        {
            bringWaitingIn();
            releaseHeldNotes (HeldByClip (held));
            build();
        });
    }

    playHead->setPosition (tracktion::toSamples (timeOf (position), sampleRate));

    if (isPlaying())
        jumpedSince = true;

    if (progress.running)
        takeProgressBaseline();

    catchUp();
}

void EditSync::sampleProgress()
{
    if (! progress.running)
        return;

    // Stopped by itself: what played ends at the last sample.
    if (! isPlaying())
    {
        progress.running = false;
        progressTimer.stopTimer();
        return;
    }

    progress.ticks = ticksPlayed();
    takeProgressBaseline();
    progress.lastSampledAt = std::chrono::steady_clock::now();
}

void EditSync::takeProgressBaseline()
{
    const auto [playHead, sampleRate] = currentPlayHead();

    if (playHead == nullptr)
        return;

    progress.baseUnlooped = playHead->getUnloopedPosition();
    progress.basePlayout = playHead->getPlayoutSyncPosition();
    progress.basePlace = ticksAt (playHead->getPosition(), sampleRate);
}

notes::Ticks EditSync::ticksPlayed() const
{
    const auto [playHead, sampleRate] = currentPlayHead();

    if (! progress.running || playHead == nullptr)
        return progress.ticks;

    const auto unlooped = playHead->getUnloopedPosition();

    if (playHead->getPlayoutSyncPosition() == progress.basePlayout && unlooped >= progress.baseUnlooped)
        return progress.ticks + std::max<notes::Ticks> (0, ticksAt (unlooped, sampleRate) - ticksAt (progress.baseUnlooped, sampleRate));

    // Tracktion has placed the playhead since (after a new tempo map, say):
    // from its place then to its place now, which wrapped if it's behind.
    const auto place = ticksAt (playHead->getPosition(), sampleRate);

    if (place >= progress.basePlace)
        return progress.ticks + (place - progress.basePlace);

    const auto range = commands::playRange (bus.project(), bus.transportSettings());
    return progress.ticks + std::max<notes::Ticks> (0, range.end - progress.basePlace) + std::max<notes::Ticks> (0, place - range.start);
}

commands::PlayProgress EditSync::playProgress() const
{
    if (! progress.started)
        return {};

    const auto running = progress.running && isPlaying();
    const auto end = running ? std::chrono::steady_clock::now() : progress.lastSampledAt;
    const auto ticks = running ? ticksPlayed() : progress.ticks;

    return { true, std::chrono::duration<double> (end - progress.startedAt).count(), ticks };
}

std::optional<commands::PlayheadWrap> EditSync::takeWrap()
{
    return std::exchange (lastWrap, std::nullopt);
}

void EditSync::loopChanged()
{
    const auto playingOnce = isPlaying() && ! bus.transportSettings().looping;

    // Played once, the clips end at the new end, or the playhead wraps into
    // a new region. Looping, they get their ends back, once the playhead
    // loops, so what's past the end is never reached. In the graph built
    // for the wrap, or else like any change (catchUp): a block or two late
    // when the gate is shut, which matters only when the playhead is that
    // close to the new end.
    waiting.clipsEnd = true;
    updateLoop (Outside::wrap);

    if (playingOnce)
        startTimer (endCheckIntervalMs);

    catchUp();
}

std::optional<notes::Ticks> EditSync::playOnceEnd() const
{
    const auto& settings = bus.transportSettings();

    if (settings.looping || ! settings.loopRegion)
        return {};

    return settings.loopRegion->end;
}

void EditSync::setClipsEnd (std::optional<notes::Ticks> end)
{
    if (end == clipsEndBy)
        return;

    // A clip that ends by both ends is the same either way.
    constexpr auto never = std::numeric_limits<notes::Ticks>::max();
    const auto unchangedUpTo = std::min (end.value_or (never), clipsEndBy.value_or (never));
    clipsEndBy = end;

    const auto& project = bus.project();

    for (const auto& track : project.tracks)
        for (const auto& clip : track.clips)
            if (hocket::project::clipEnd (project, clip) > unchangedUpTo)
                syncClip (clip.id);
}

void EditSync::timerCallback()
{
    auto& transport = tracktionEdit->getTransport();

    // Stopped by itself (stoppedByItself): the clips get their ends back.
    if (! transport.isPlaying())
    {
        stopTimer();
        bringInLine ([this] { settleStopped(); });
        scheduleGate();
        return;
    }

    // Loop on again: loopChanged has given them back.
    if (bus.transportSettings().looping)
    {
        stopTimer();
        return;
    }

    const auto [playHead, sampleRate] = currentPlayHead();

    if (playHead == nullptr || playHead->getPosition() < tracktion::toSamples (loopRange().getEnd(), sampleRate))
        return;

    // Asked for, so not a stop by itself. By now the playhead may be a block
    // or two past the end, but the clips end there (clipsEndBy), so nothing
    // after it was heard.
    sampleProgress();
    progress.running = false;
    progressTimer.stopTimer();

    stopTimer();
    playRequested = false;
    transport.stop (false, false);
    bringInLine ([this] { settleStopped(); });
    scheduleGate();
}
}
