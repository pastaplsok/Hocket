// Bug sweep, area 2 (the engine): each finding as a test, written before its
// fix, and PR #2's review's (docs/history/milestone-1.md, "Bug sweep, area 2").

#include "DrumTesting.h"
#include "EngineTesting.h"

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <thread>

using namespace hocket;
using namespace hocket::testing;
using namespace std::chrono_literals;

namespace
{
    // At 120 BPM and 44.1 kHz.
    constexpr int quarter = 22050;
    constexpr int barSamples = 4 * quarter;
    constexpr int blockSize = FakeAudioDevice::blockSize;
    constexpr int kick = 36;
    constexpr int e3 = 52;

    const std::string wholeBarE3 = "@length 1bar\n\n1.1 E3 1/1 v100\n";

    // The samples where `note` is struck, in [from, to).
    std::vector<std::int64_t> struck (const std::vector<MidiRecorder::Event>& events, int note, std::int64_t from, std::int64_t to)
    {
        std::vector<std::int64_t> found;

        for (const auto& e : events)
            if (e.note == note && e.on && e.sample >= from && e.sample < to)
                found.push_back (e.sample);

        return found;
    }

    // Three bars, by trk-end's clip at 3.1, which has no instrument: trk-lead
    // with a synth, trk-drums with a drum sampler whose kit isn't installed
    // (silent, but its MIDI is recorded), and with `extra`, trk-extra, a
    // synth holding E3 through bar 1. Nothing sounds in bars 1 and 2.
    project::Project threeBars (std::vector<TestClip> leadClips, bool extra)
    {
        auto end = makeTrack ("trk-end", "End", { makeClip ("clp-end", 2 * bar, "@length 1bar\n\n1.1 C3 1/16 v100\n") });
        end.track.devices.clear();
        std::vector<TestTrack> tracks { makeTrack ("trk-lead", "Lead", std::move (leadClips)), drumsTrack ("not-installed", {}), std::move (end) };

        if (extra)
            tracks.push_back (makeTrack ("trk-extra", "Extra", { makeClip ("clp-extra", 0, wholeBarE3) }));

        return makeProject (std::move (tracks));
    }
}

//==============================================================================
// Finding 1: a clip that appears under the playhead struck the notes it had
// sounding there at once, part-way through (Tracktion's LoopingMidiNode, new,
// has no node before it to take sounding notes from). SPEC §3.3: a note a
// change adds starts the next time the playhead reaches its start, on every
// instrument. Each change comes at 1.2, inside a note that starts at 1.1.
TEST_CASE ("sweep: a clip that appears under the playhead, added, moved there or brought back by undo, waits for its notes' starts")
{
    using Change = std::function<commands::Result (commands::CommandBus&)>;

    struct Case
    {
        const char* what;
        std::vector<TestClip> leadClips;
        bool extra = false;
        std::vector<commands::Command> setUp; // before play
        Change change;
        int note = e3;
        int recorderTrack = 0; // -1: listen to the output instead
    };

    const Case cases[] = {
        { "a clip added", {}, false, {},
          [] (commands::CommandBus& bus) { return bus.execute (commands::AddClip { "trk-lead", "1.1", commands::ClipText { wholeBarE3 }, {}, {} }, claude); } },
        { "a clip moved there", { makeClip ("clp-a", bar, wholeBarE3) }, false, {},
          [] (commands::CommandBus& bus) { return bus.execute (commands::MoveClip { "clp-a", "1.1", {} }, claude); } },
        { "a clip moved there from another track", {}, false, { commands::AddClip { "trk-end", "2.1", commands::ClipText { wholeBarE3 }, "clp-a", {} } },
          [] (commands::CommandBus& bus) { return bus.execute (commands::MoveClip { "clp-a", "1.1", "trk-lead" }, claude); } },
        { "a removed clip brought back by undo", { makeClip ("clp-a", 0, wholeBarE3) }, false, { commands::RemoveClip { "clp-a" } },
          [] (commands::CommandBus& bus) { return bus.undo (claude, commands::UndoScope::anyAuthor); } },
        { "a drum clip added, on the drum sampler", {}, false, {},
          [] (commands::CommandBus& bus) { return bus.execute (commands::AddClip { "trk-drums", "1.1", commands::ClipText { "@length 1bar\n\n1.1 C2 1/2 v100\n" }, {}, {} }, claude); },
          kick, 1 },
        { "a removed track brought back by undo, with its clip", {}, true, { commands::RemoveTrack { "trk-extra" } },
          [] (commands::CommandBus& bus) { return bus.undo (claude, commands::UndoScope::anyAuthor); }, e3, -1 },
    };

    for (const auto& c : cases)
    {
        const std::string what = c.what;
        CAPTURE (what);
        FakeAudioDevice device;
        commands::CommandBus bus (threeBars (c.leadClips, c.extra));
        engine::EditSync sync (testEngine(), bus);

        for (const auto& command : c.setUp)
            REQUIRE (bus.execute (command, claude).ok);

        auto* recorder = c.recorderTrack >= 0 ? &MidiRecorder::addTo (sync.edit(), c.recorderTrack) : nullptr;
        sync.edit().dispatchPendingUpdatesSynchronously();
        REQUIRE (timedPlay (bus, lee).ok);

        device.play (quarter); // to 1.2
        const auto result = c.change (bus);
        INFO (result.message);
        REQUIRE (result.ok);
        sync.edit().dispatchPendingUpdatesSynchronously(); // as the app's message thread would, straight after
        letEditSettle (device, sync);
        device.play (3 * barSamples - 3 * blockSize); // round to 1.2 again

        const auto nextPass = 3 * barSamples;

        if (recorder != nullptr)
        {
            const auto events = recorder->recorded();
            INFO (historyOf (c.note, events));
            CHECK (struck (events, c.note, quarter, nextPass - blockSize).empty());
            const auto atStart = struck (events, c.note, nextPass - blockSize, nextPass + quarter);
            CHECK (atStart.size() == 1);
            CHECK ((! atStart.empty() && std::abs (atStart.front() - nextPass) <= blockSize));
        }
        else
        {
            const auto& out = device.output().buffer;
            CHECK (peakBetween (out, quarter + 2 * blockSize, nextPass - blockSize) < 1.0e-4f);
            CHECK (peakBetween (out, nextPass, nextPass + quarter) > 1.0e-3f);
        }
    }
}

//==============================================================================
// Left open by finding 1's fix, and fixed in the same PR (Lee, 2026-11-27):
// Tracktion builds each graph against the last one it built, played or not,
// so a note-off that one graph was to send was lost when another was built
// before a block played it. Several requests landing in one audio block (one
// client sending edits in one turn, say) could leave the notes they took
// away sounding. Each request here takes away a note that's sounding but the
// last, which moves the song's end, and Tracktion builds after each, as its
// 1 ms timer would between two requests, before a block plays.
TEST_CASE ("sweep: several changes inside one audio block, each taking away a sounding note, end every note")
{
    constexpr int c2 = 36;
    constexpr int g3 = 55;

    // Each track holds a note through bar 1 of a two-bar clip, so a note left
    // on would sound until the clip ends, at 3.1.
    commands::CommandBus bus (makeProject ({
        makeTrack ("trk-lead", "Lead", { makeClip ("clp-lead", 0, "@length 2bar\n\n1.1 E3 1/1 v100\n") }),
        makeTrack ("trk-bass", "Bass", { makeClip ("clp-bass", 0, "@length 2bar\n\n1.1 C2 1/1 v100\n") }),
        makeTrack ("trk-pad", "Pad", { makeClip ("clp-pad", 0, "@length 2bar\n\n1.1 G3 1/1 v100\n") }),
    }));

    FakeAudioDevice device;
    engine::EditSync sync (testEngine(), bus);
    const std::array<MidiRecorder*, 3> recorders { &MidiRecorder::addTo (sync.edit(), 0), &MidiRecorder::addTo (sync.edit(), 1),
                                                   &MidiRecorder::addTo (sync.edit(), 2) };
    sync.edit().dispatchPendingUpdatesSynchronously();
    REQUIRE (timedPlay (bus, lee).ok);
    device.play (quarter); // to 1.2: all three sounding

    const commands::Command changes[] = {
        commands::WriteClip { "clp-lead", "@length 2bar\n" },
        commands::WriteClip { "clp-bass", "@length 2bar\n\n2.1 C2 1/4 v100\n" },
        commands::WriteClip { "clp-pad", "@length 2bar\n" },
        commands::AddClip { "trk-lead", "3.1", commands::ClipText { "@length 1bar\n\n1.1 C3 1/4 v100\n" }, {}, {} },
    };

    for (const auto& change : changes)
    {
        const auto result = bus.execute (change, claude);
        INFO (result.message);
        REQUIRE (result.ok);
        sync.edit().dispatchPendingUpdatesSynchronously(); // Tracktion's 1 ms timer, between two requests
    }

    letEditSettle (device, sync);
    checkEditMatches (sync, bus);
    device.play (barSamples - quarter - 4 * blockSize); // to a block before 2.1

    const std::pair<std::size_t, int> taken[] = { { 0, e3 }, { 1, c2 }, { 2, g3 } };

    for (const auto& [track, note] : taken)
    {
        CAPTURE (track);
        CAPTURE (note);
        const auto events = recorders[track]->recorded();
        INFO (historyOf (note, events));

        // Off by 2.1, and soon after the changes: a block or two, and the
        // block or two the later ones wait for one that has played.
        std::vector<MidiRecorder::Event> inBar1;
        std::ranges::copy_if (events, std::back_inserter (inBar1), [] (const MidiRecorder::Event& e) { return e.sample < barSamples - blockSize; });
        CHECK (notesLeftOn (inBar1).empty());

        const auto off = std::ranges::find_if (inBar1, [note] (const MidiRecorder::Event& e) { return e.note == note && ! e.on && e.sample >= quarter; });
        CHECK ((off != inBar1.end() && off->sample <= quarter + 8 * blockSize));
    }
}

//==============================================================================
// Finding 2: a kit that wasn't there when a track's sampler asked for it
// stayed silent until a restart, even once installed and assigned again.
TEST_CASE ("sweep: a kit installed after its track asked for it is loaded once it's there")
{
    Kits kits;
    kits.open(); // no kits yet
    commands::CommandBus bus (makeProject ({ drumsTrack ("user/late", { makeClip ("clp-beat", 0, "@length 1bar\n\n1.1 C2 1/16 v127\n") }) }));
    bus.setKitCatalog (&*kits.catalog);

    FakeAudioDevice device;
    engine::EditSync sync (testEngine(), bus, &*kits.library);
    kits.library->waitUntilIdle();

    const auto kickSample = tone (2000, 0.05, 0.5f);
    kits.write ("late", { { "kick", kick, { kickSample } } });

    // The library's looks, every half second.
    kits.library->checkForChanges();
    kits.library->checkForChanges();
    kits.library->waitUntilIdle();

    REQUIRE (timedPlay (bus, lee).ok);
    device.play (barSamples / 2);
    CHECK (mismatches (device.output().buffer, 0, 0, 4000, [&kickSample] (int i) { return at (kickSample, i); }, 1.0e-6f) == "");
    REQUIRE (bus.execute (commands::Stop {}, lee).ok);
}

TEST_CASE ("sweep: a user kit that's broken when a track asks for it is loaded once it's fixed")
{
    Kits kits;
    kits.write ("fixed", { { "kick", kick, { tone (2000, 0.05, 0.5f) } } });
    std::ofstream (kits.userFolder / pathFromUtf8 ("fixed") / pathFromUtf8 ("kit.json"), std::ios::binary) << "{ not a manifest";
    kits.open();

    std::vector<std::unique_ptr<engine::PlayableKit>> delivered;
    const auto subscription = kits.library->subscribe ("user/fixed", 44100.0, [&delivered] (std::unique_ptr<engine::PlayableKit> kit) { delivered.push_back (std::move (kit)); });
    kits.library->waitUntilIdle();
    REQUIRE (delivered.size() == 1);
    CHECK (delivered.back()->pieceOn (kick) == nullptr); // silent

    kits.write ("fixed", { { "kick", kick, { tone (2000, 0.05, 0.5f) } } });
    kits.library->checkForChanges();
    kits.library->checkForChanges();
    kits.library->waitUntilIdle();

    REQUIRE (delivered.size() == 2);
    CHECK (delivered.back()->pieceOn (kick) != nullptr);
}

//==============================================================================
// Finding 4: a user kit's kit.json saved after the catalog read it, but
// before a track first used it, played as the catalog read it, for good.
TEST_CASE ("sweep: a user kit's kit.json saved before its first use is taken in")
{
    Kits kits;
    kits.write ("k", { { "kick", kick, { tone (2000, 0.05, 0.5f) }, "0dB" } });
    kits.open(); // the catalog reads it: 0dB

    std::this_thread::sleep_for (20ms);
    kits.write ("k", { { "kick", kick, { tone (2000, 0.05, 0.5f) }, "-12dB" } });

    std::vector<float> gains;
    const auto subscription = kits.library->subscribe ("user/k", 44100.0, [&gains] (std::unique_ptr<engine::PlayableKit> kit)
    {
        if (kit != nullptr && kit->pieceOn (kick) != nullptr)
            gains.push_back (kit->pieceOn (kick)->gain);
    });

    kits.library->waitUntilIdle();
    kits.library->checkForChanges();
    kits.library->checkForChanges();
    kits.library->waitUntilIdle();

    REQUIRE_FALSE (gains.empty());
    CHECK (gains.back() == doctest::Approx (0.251189f)); // -12 dB
}

TEST_CASE ("sweep: a track taking a watched kit doesn't hide a change from the tracks already playing it")
{
    Kits kits;
    kits.write ("k", { { "kick", kick, { tone (2000, 0.05, 0.5f) }, "0dB" } });
    kits.open();

    std::vector<float> first;
    const auto a = kits.library->subscribe ("user/k", 44100.0, [&first] (std::unique_ptr<engine::PlayableKit> kit) { first.push_back (kit->pieceOn (kick)->gain); });
    kits.library->waitUntilIdle();
    REQUIRE (first.size() == 1);

    // Saved, and a second track takes the kit before the library has looked twice.
    std::this_thread::sleep_for (20ms);
    kits.write ("k", { { "kick", kick, { tone (2000, 0.05, 0.5f) }, "-12dB" } });
    kits.library->checkForChanges();
    const auto b = kits.library->subscribe ("user/k", 44100.0, [] (std::unique_ptr<engine::PlayableKit>) {});
    kits.library->waitUntilIdle();

    kits.library->checkForChanges();
    kits.library->checkForChanges();
    kits.library->waitUntilIdle();

    CHECK (first.back() == doctest::Approx (0.251189f));
}

//==============================================================================
// Finding 3: libsamplerate refuses a ratio over 256, and nothing on the
// loader thread caught its exception, so the process ended. A sample at a
// rate it can't take is refused when the kit is read; anything that goes
// wrong while a kit loads leaves it silent, saying why.
TEST_CASE ("sweep: a kit with a sample at a rate the converter can't take can't be used, and says why")
{
    Kits kits;
    kits.write ("lowrate", { { "kick", kick, { tone (50, 0.5, 0.5f) } } }, 100.0);
    kits.open();

    const auto found = kits.catalog->find ("user/lowrate");
    CHECK (found.kit == nullptr);
    CHECK (found.problem.find ("100 Hz") != std::string::npos);
}

TEST_CASE ("sweep: a kit that can't be converted to the rate it's asked for is silent, with why, and the process carries on")
{
    Kits kits;
    kits.write ("k", { { "kick", kick, { tone (2000, 0.05, 0.5f) } } });
    kits.open();

    // 44.1 kHz samples at 30 Hz: a ratio of 1/1470, past libsamplerate's 1/256.
    std::vector<std::unique_ptr<engine::PlayableKit>> delivered;
    const auto subscription = kits.library->subscribe ("user/k", 30.0, [&delivered] (std::unique_ptr<engine::PlayableKit> kit) { delivered.push_back (std::move (kit)); });
    kits.library->waitUntilIdle();

    REQUIRE (delivered.size() == 1);
    CHECK (delivered.front()->pieceOn (kick) == nullptr);

    const auto& report = kits.catalog->find ("user/k").kit->loaded;
    REQUIRE (report.problems.size() == 1);
    CHECK (report.problems.front().find ("couldn't be loaded") != std::string::npos);
    CHECK (report.failed.find ("libsamplerate can't convert from 44100") != std::string::npos);

    // The library carries on: at a rate it can convert to, the kit plays.
    const auto again = kits.library->subscribe ("user/k", 48000.0, [&delivered] (std::unique_ptr<engine::PlayableKit> kit) { delivered.push_back (std::move (kit)); });
    kits.library->waitUntilIdle();
    REQUIRE (delivered.size() == 2);
    CHECK (delivered.back()->pieceOn (kick) != nullptr);
}

//==============================================================================
// Smaller, by reading: the cache kept every version of every sample it had
// loaded, for the session. It keeps only what a kit still uses.
TEST_CASE ("sweep: the kit library's cache keeps only samples a kit still uses")
{
    Kits kits;
    kits.write ("k", { { "kick", kick, { tone (2000, 0.05, 0.5f) } } });
    kits.open();

    // As a sampler does: it keeps the kit it plays, and lets the one before go.
    std::unique_ptr<engine::PlayableKit> playing;
    const auto subscription = kits.library->subscribe ("user/k", 44100.0, [&playing] (std::unique_ptr<engine::PlayableKit> kit) { playing = std::move (kit); });
    kits.library->waitUntilIdle();
    CHECK (kits.library->counts().cached == 1);

    const auto lookTwice = [&kits]
    {
        kits.library->checkForChanges();
        kits.library->checkForChanges();
        kits.library->waitUntilIdle();
    };

    // The sample saved again, three times: each new version is decoded, and
    // the one before goes once the kit that used it has.
    for (int save = 1; save <= 3; ++save)
    {
        CAPTURE (save);
        std::this_thread::sleep_for (20ms);
        kits.write ("k", { { "kick", kick, { tone (2000 + save * 10, 0.05, 0.5f) } } });
        lookTwice();
        REQUIRE (playing != nullptr);
        CHECK (playing->pieceOn (kick)->length == static_cast<std::size_t> (2000 + save * 10));
        CHECK (kits.library->counts().cached <= 2); // this version, and perhaps the last until its kit had gone
    }

    // A level, in kit.json alone, which decodes nothing: by now only the
    // latest version is kept.
    std::this_thread::sleep_for (20ms);
    const auto manifest = kits.userFolder / pathFromUtf8 ("k") / pathFromUtf8 ("kit.json");
    std::string text;
    {
        std::ifstream in (manifest, std::ios::binary);
        text.assign (std::istreambuf_iterator<char> (in), {});
    }
    text.replace (text.find ("\"0dB\""), 5, "\"-3dB\"");
    std::ofstream (manifest, std::ios::binary) << text;
    const auto decodedBefore = kits.library->counts().decodes;
    lookTwice();
    CHECK (kits.library->counts().decodes == decodedBefore);
    CHECK (playing->pieceOn (kick)->gain == doctest::Approx (0.707946f));
    CHECK (kits.library->counts().cached == 1);
}

// Smaller, by reading: a drum sampler kept a raw pointer to its library, and
// would call into it after it had ended. It holds a weak reference.
TEST_CASE ("sweep: a drum sampler whose kit library has ended plays nothing, and carries on")
{
    Kits kits;
    kits.write ("k", { { "kick", kick, { tone (2000, 0.05, 0.5f) } } });
    kits.open();
    commands::CommandBus bus (makeProject ({ drumsTrack ("user/k", {}) }));
    bus.setKitCatalog (&*kits.catalog);
    engine::EditSync sync (testEngine(), bus, &*kits.library);
    kits.library->waitUntilIdle();

    auto& sampler = samplerOf (sync);
    kits.library.reset();

    // At a new rate it asks its library again: there's none now.
    sampler.initialise ({ tracktion::TimePosition(), 48000.0, 256 });
    CHECK (sampler.kitRate() == 48000.0);
    sampler.setKit (nullptr, "user/k");
    CHECK (sampler.kitName() == "user/k");
}

//==============================================================================
// PR #2's review (2026-12-04). The gate held: these two, from its throwaway
// tests, pass as the code is, and stay as tests of a track and a clip
// removed and back under the same ID inside one batch.
namespace
{
    void runMessages (int milliseconds) { juce::MessageManager::getInstance()->runDispatchLoopUntil (milliseconds); }

    // The first sample at or after `from` where `note` is ended (a note-off,
    // or all notes off), or -1.
    std::int64_t endedAt (const std::vector<MidiRecorder::Event>& events, int note, std::int64_t from)
    {
        for (const auto& e : events)
            if (e.sample >= from && ((e.note == note && ! e.on) || e.note < 0))
                return e.sample;

        return -1;
    }
}

TEST_CASE ("review: a track removed and brought back by undo in one batch, its sounding clip removed with them, ends the note")
{
    commands::CommandBus bus (makeProject ({
        makeTrack ("trk-lead", "Lead", { makeClip ("clp-lead", 0, "@length 2bar\n\n1.1 E3 1/1 v100\n") }),
        makeTrack ("trk-bass", "Bass", { makeClip ("clp-bass", 0, "@length 2bar\n\n2.1 C2 1/4 v100\n") }),
    }));

    FakeAudioDevice device;
    engine::EditSync sync (testEngine(), bus);
    auto& lead = MidiRecorder::addTo (sync.edit(), 0);
    sync.edit().dispatchPendingUpdatesSynchronously();
    REQUIRE (timedPlay (bus, lee).ok);
    device.play (quarter); // 1.2: E3 sounding

    // In at once, so the gate is shut for the rest.
    REQUIRE (bus.execute (commands::WriteClip { "clp-bass", "@length 2bar\n\n2.1 C2 1/4 v100\n2.2 D2 1/4 v100\n" }, claude).ok);
    CHECK_FALSE (sync.changesWaiting());
    REQUIRE (bus.execute (commands::RemoveTrack { "trk-lead" }, claude).ok);
    CHECK (sync.changesWaiting());
    REQUIRE (bus.undo (claude, commands::UndoScope::anyAuthor).ok);
    REQUIRE (bus.execute (commands::RemoveClip { "clp-lead" }, claude).ok);

    letChangesIn (device, sync);
    checkEditMatches (sync, bus);
    letEditSettle (device, sync);
    checkEditMatches (sync, bus);
    device.play (barSamples - quarter - 20 * blockSize);

    const auto events = lead.recorded();
    INFO (historyOf (e3, events));
    CHECK (notesLeftOn (events).empty());
}

TEST_CASE ("review: a sounding clip removed and added again under its ID on another track in one batch: the old note ends, the new one waits for its start")
{
    commands::CommandBus bus (makeProject ({
        makeTrack ("trk-lead", "Lead", { makeClip ("clp-a", 0, "@length 2bar\n\n1.1 E3 1/1 v100\n") }),
        makeTrack ("trk-bass", "Bass", { makeClip ("clp-bass", 0, "@length 2bar\n\n2.1 C2 1/4 v100\n") }),
        makeTrack ("trk-pad", "Pad", {}),
    }));

    FakeAudioDevice device;
    engine::EditSync sync (testEngine(), bus);
    auto& lead = MidiRecorder::addTo (sync.edit(), 0);
    auto& pad = MidiRecorder::addTo (sync.edit(), 2);
    sync.edit().dispatchPendingUpdatesSynchronously();
    REQUIRE (timedPlay (bus, lee).ok);
    device.play (quarter);

    REQUIRE (bus.execute (commands::WriteClip { "clp-bass", "@length 2bar\n\n2.1 C2 1/4 v100\n2.2 D2 1/4 v100\n" }, claude).ok);
    REQUIRE (bus.execute (commands::RemoveClip { "clp-a" }, claude).ok);
    CHECK (sync.changesWaiting());
    const auto added = bus.execute (commands::AddClip { "trk-pad", "1.1", commands::ClipText { "@length 2bar\n\n1.1 E3 1/1 v100\n" }, "clp-a", {} }, claude);
    INFO (added.message);
    REQUIRE (added.ok);

    letChangesIn (device, sync);
    checkEditMatches (sync, bus);
    letEditSettle (device, sync);
    checkEditMatches (sync, bus);

    // Round to the next pass of the two-bar song, and a quarter into it.
    device.play (2 * barSamples + quarter - device.output().buffer.getNumSamples());

    const auto leadEvents = lead.recorded();
    const auto padEvents = pad.recorded();
    INFO ("lead: " << historyOf (e3, leadEvents));
    INFO ("pad: " << historyOf (e3, padEvents));

    const auto off = endedAt (leadEvents, e3, quarter);
    CHECK ((off >= 0 && off <= quarter + 16 * blockSize));
    CHECK (struck (padEvents, e3, quarter, 2 * barSamples - blockSize).empty());
    const auto atStart = struck (padEvents, e3, 2 * barSamples - blockSize, 2 * barSamples + quarter);
    CHECK (atStart.size() == 1);
}

//==============================================================================
// Review finding 1 (on main before the PR): a clip shortened so it ends before
// the playhead kept the Tracktion clip, and Tracktion runs a clip's player
// only until 8 beats past its end, so the note it had sounding was never
// ended: it sounded on until the next pass reached the clip's start. Such a
// shortening is handled like a move, whatever the distance. Each case comes
// at 6.2, where an eight-bar clip has A3 sounding; the song runs to 11.1.
TEST_CASE ("review 1: a clip shortened to end before the playhead ends the note it had sounding, and one that still ends after it doesn't")
{
    constexpr int a3 = 57;
    const std::string eightBars = "@length 8bar\n\n1.1 C3 1/1 v100\n2.1 D3 1/1 v100\n3.1 E3 1/1 v100\n4.1 F3 1/1 v100\n"
                                  "5.1 G3 1/1 v100\n6.1 A3 1/1 v100\n7.1 B3 1/1 v100\n8.1 C4 1/1 v100\n";

    struct Case
    {
        const char* what;
        std::string startText;    // clp-x's file before play
        std::string write;        // then rewritten to this at 6.2, or with none, the write before play undone
        bool linked = false;      // clp-y, on trk-pad, plays the same file
        bool endsNow = true;      // false: A3 sounds on to its end at 7.1
    };

    const Case cases[] = {
        { "cut to one bar, ending 20 beats before the playhead", eightBars, "@length 1bar\n\n1.1 C3 1/1 v100\n" },
        { "cut to five bars, ending a beat before the playhead", eightBars,
          "@length 5bar\n\n1.1 C3 1/1 v100\n2.1 D3 1/1 v100\n3.1 E3 1/1 v100\n4.1 F3 1/1 v100\n5.1 G3 1/1 v100\n" },
        { "cut to one bar, with a clip linked to it on another track", eightBars, "@length 1bar\n\n1.1 C3 1/1 v100\n", true },
        { "a lengthening from one bar to eight undone", "@length 1bar\n\n1.1 C3 1/1 v100\n", {} },
        { "cut to six bars, still ending after the playhead", eightBars,
          "@length 6bar\n\n1.1 C3 1/1 v100\n2.1 D3 1/1 v100\n3.1 E3 1/1 v100\n4.1 F3 1/1 v100\n5.1 G3 1/1 v100\n6.1 A3 1/1 v100\n", false, false },
    };

    for (const auto& c : cases)
    {
        const std::string what = c.what;
        CAPTURE (what);

        const auto x = makeClip ("clp-x", 0, c.startText);
        std::vector<TestTrack> tracks { makeTrack ("trk-lead", "Lead", { x }),
                                        makeTrack ("trk-end", "End", { makeClip ("clp-end", 9 * bar, "@length 1bar\n\n1.1 C2 1/16 v100\n") }) };

        if (c.linked)
            tracks.push_back (makeTrack ("trk-pad", "Pad", { linkedClip ("clp-y", 0, x) }));

        commands::CommandBus bus (makeProject (std::move (tracks)));
        FakeAudioDevice device;
        engine::EditSync sync (testEngine(), bus);
        std::vector<MidiRecorder*> recorders { &MidiRecorder::addTo (sync.edit(), 0) };

        if (c.linked)
            recorders.push_back (&MidiRecorder::addTo (sync.edit(), 2));

        sync.edit().dispatchPendingUpdatesSynchronously();

        if (c.write.empty())
            REQUIRE (bus.execute (commands::WriteClip { "clp-x", eightBars }, claude).ok);

        REQUIRE (timedPlay (bus, lee).ok);
        const auto changeAt = 5 * barSamples + quarter; // 6.2
        device.play (changeAt);

        const auto result = c.write.empty() ? bus.undo (claude, commands::UndoScope::anyAuthor) : bus.execute (commands::WriteClip { "clp-x", c.write }, claude);
        INFO (result.message);
        REQUIRE (result.ok);
        letChangesIn (device, sync);
        letEditSettle (device, sync);
        checkEditMatches (sync, bus);
        device.play (6 * barSamples + 2 * quarter - device.output().buffer.getNumSamples()); // to 7.3

        for (auto* recorder : recorders)
        {
            const auto events = recorder->recorded();
            INFO (historyOf (a3, events));
            const auto off = endedAt (events, a3, changeAt);

            if (c.endsNow)
                CHECK ((off >= 0 && off <= changeAt + 16 * blockSize));
            else
                CHECK (std::abs (off - 6 * barSamples) <= blockSize); // at its own end, 7.1

            CHECK (struck (events, a3, changeAt, 7 * barSamples).empty()); // not struck again
            CHECK (notesLeftOn (events).empty());                          // the clip no longer reaches 7.3
        }
    }
}

// A time signature can't do the same: clips keep their length in time, and
// the bus refuses one they wouldn't be whole bars of, so a clip under the
// playhead keeps its end, and its note sounds on.
TEST_CASE ("review 1: a time signature changed during playback leaves the clips' ends, and a note under the playhead sounds on")
{
    constexpr int a3 = 57;
    commands::CommandBus bus (makeProject ({
        makeTrack ("trk-lead", "Lead", { makeClip ("clp-x", 0, "@length 8bar\n\n1.1 C3 1/1 v100\n2.1 D3 1/1 v100\n3.1 E3 1/1 v100\n4.1 F3 1/1 v100\n"
                                                                "5.1 G3 1/1 v100\n6.1 A3 1/1 v100\n7.1 B3 1/1 v100\n8.1 C4 1/1 v100\n") }),
    }));

    FakeAudioDevice device;
    engine::EditSync sync (testEngine(), bus);
    auto& lead = MidiRecorder::addTo (sync.edit(), 0);
    sync.edit().dispatchPendingUpdatesSynchronously();
    REQUIRE (timedPlay (bus, lee).ok);
    const auto changeAt = 5 * barSamples + quarter; // 6.2
    device.play (changeAt);

    const auto refused = bus.execute (commands::SetTimeSignature { "3/4" }, claude);
    INFO (refused.message);
    CHECK_FALSE (refused.ok); // eight bars of 4/4 aren't whole bars of 3/4

    REQUIRE (bus.execute (commands::SetTimeSignature { "2/4" }, claude).ok); // sixteen bars of 2/4, as long
    letChangesIn (device, sync);
    letEditSettle (device, sync);
    checkEditMatches (sync, bus);
    device.play (6 * barSamples - blockSize - device.output().buffer.getNumSamples()); // a block before 7.1

    const auto events = lead.recorded();
    INFO (historyOf (a3, events));
    CHECK (endedAt (events, a3, changeAt) < 0);
    CHECK (struck (events, a3, changeAt, 6 * barSamples).empty());
    CHECK (notesLeftOn (events) == std::vector<int> { a3 });
}

//==============================================================================
// Review finding 2: while the device plays no blocks, the gate stays shut and
// changes wait, as they should, but its timer looked every millisecond, and
// nothing said audio wasn't reaching the device.
namespace
{
    // Two tracks holding notes, playing to 1.2; a change taking the bass's
    // note away goes in at once, and one taking the lead's waits for that
    // one's graph to play.
    struct Stalled
    {
        commands::CommandBus bus { makeProject ({
            makeTrack ("trk-lead", "Lead", { makeClip ("clp-lead", 0, "@length 2bar\n\n1.1 E3 1/1 v100\n") }),
            makeTrack ("trk-bass", "Bass", { makeClip ("clp-bass", 0, "@length 2bar\n\n1.1 C2 1/1 v100\n") }),
        }) };

        FakeAudioDevice device;
        engine::EditSync sync { testEngine(), bus };
        MidiRecorder& lead = MidiRecorder::addTo (sync.edit(), 0);
        MidiRecorder& bass = MidiRecorder::addTo (sync.edit(), 1);

        Stalled()
        {
            sync.edit().dispatchPendingUpdatesSynchronously();
            REQUIRE (timedPlay (bus, lee).ok);
            device.play (quarter); // 1.2: E3 and C2 sounding
            REQUIRE (bus.execute (commands::WriteClip { "clp-bass", "@length 2bar\n" }, claude).ok);
            REQUIRE_FALSE (sync.changesWaiting());
            REQUIRE (bus.execute (commands::WriteClip { "clp-lead", "@length 2bar\n" }, claude).ok);
            REQUIRE (sync.changesWaiting());
        }

        // Blocks again, until the change waiting is in, running the message
        // loop for `waitMs` after each: while no blocks came, the gate's
        // timer looked only every 50 ms.
        int playUntilIn (int waitMs)
        {
            int blocks = 0;

            for (; sync.changesWaiting() && blocks < 40; ++blocks)
            {
                device.play (blockSize);
                runMessages (waitMs);
            }

            return blocks;
        }

        // A stop Tracktion makes by itself reaches EditSync only through its
        // gate's timer, which looks every 50 ms once no blocks have come for
        // 100 ms (gotchas.md): runs the message loop until the gate has let
        // the waiting changes in, at most 2 s. A fixed wait of 20 ms failed
        // once, in a fresh clone's full run, though 80 runs of the case alone
        // never needed more (step 11, part 4); when it does, it says so.
        void letGateLook()
        {
            const auto start = std::chrono::steady_clock::now();
            bool waited = false;

            while (sync.changesWaiting() && std::chrono::steady_clock::now() - start < std::chrono::seconds (2))
            {
                waited = true;
                runMessages (5);
            }

            if (waited)
                MESSAGE ("the gate let the waiting change in " << std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count()
                                                               << " ms after the fixed wait");
        }

        // A while later, nothing left on.
        void checkAllEnded()
        {
            device.play (quarter);
            runMessages (5);
            const auto leadEvents = lead.recorded();
            const auto bassEvents = bass.recorded();
            INFO ("lead: " << historyOf (e3, leadEvents));
            INFO ("bass: " << historyOf (36, bassEvents));
            CHECK (notesLeftOn (leadEvents).empty());
            CHECK (notesLeftOn (bassEvents).empty());
        }
    };
}

TEST_CASE ("review 2: while the device plays no blocks, changes wait, the gate looks less often, and after 2 s the transport says audio isn't reaching the device")
{
    Stalled s;

    // A moment without blocks: the gate looks less often.
    runMessages (300);
    CHECK (s.sync.changesWaiting());
    CHECK (s.sync.gateTimerIntervalMs() >= 20);
    CHECK_FALSE (s.sync.audioStalledFor().has_value());

    // About 2 s: the transport says so.
    runMessages (1900);
    CHECK (s.sync.changesWaiting());
    CHECK (s.bus.isPlaying() == true);
    const auto stalled = s.sync.audioStalledFor();
    REQUIRE (stalled.has_value());
    CHECK (*stalled >= 2.0);
    CHECK (*stalled < 3.0);

    // Blocks again: the change goes in within two, and a look, and it's over.
    const auto blocks = s.playUntilIn (60);
    CHECK (blocks <= 3);
    CHECK_FALSE (s.sync.audioStalledFor().has_value());
    letEditSettle (s.device, s.sync);
    checkEditMatches (s.sync, s.bus);
    CHECK (s.sync.gateTimerIntervalMs() == 0); // nothing waits
    s.checkAllEnded();
}

TEST_CASE ("review 2: after the device has played no blocks for a while, a stop, a seek or the device restarting lets the waiting change in")
{
    Stalled s;
    runMessages (300);
    REQUIRE (s.sync.changesWaiting());

    SUBCASE ("a stop")
    {
        REQUIRE (s.bus.execute (commands::Stop {}, lee).ok);
        CHECK_FALSE (s.sync.changesWaiting());
        checkEditMatches (s.sync, s.bus);
    }

    SUBCASE ("a seek")
    {
        REQUIRE (s.bus.execute (commands::Seek { "1.3" }, lee).ok);
        CHECK_FALSE (s.sync.changesWaiting());
        checkEditMatches (s.sync, s.bus);
        letEditSettle (s.device, s.sync);
    }

    SUBCASE ("play, which while playing is already done, doesn't")
    {
        const auto result = s.bus.execute (commands::Play {}, lee);
        CHECK (result.message == "already playing");
        CHECK (s.sync.changesWaiting());
        CHECK (s.playUntilIn (60) <= 3);
    }

    SUBCASE ("the device restarting, with new settings: Tracktion stops the transport")
    {
        auto& devices = testEngine().getDeviceManager();
        auto& hosted = devices.getHostedAudioDeviceInterface();
        hosted.prepareToPlay (FakeAudioDevice::sampleRate, 2 * blockSize);
        devices.dispatchPendingUpdates();
        runMessages (20);
        hosted.prepareToPlay (FakeAudioDevice::sampleRate, blockSize);
        devices.dispatchPendingUpdates();
        runMessages (20);
        CHECK (s.bus.isPlaying() == false);
        s.letGateLook();
        CHECK_FALSE (s.sync.changesWaiting());
        checkEditMatches (s.sync, s.bus);
    }

    SUBCASE ("the device closed and opened again: Tracktion stops the transport")
    {
        auto& devices = testEngine().getDeviceManager();
        devices.deviceManager.closeAudioDevice();
        runMessages (50);
        CHECK (s.bus.isPlaying() == true); // closed, still playing
        CHECK (s.sync.changesWaiting());
        devices.deviceManager.restartLastAudioDevice();
        devices.dispatchPendingUpdates();
        runMessages (50);
        REQUIRE (devices.deviceManager.getCurrentAudioDevice() != nullptr);
        CHECK (s.bus.isPlaying() == false);
        s.letGateLook();
        CHECK_FALSE (s.sync.changesWaiting());
        checkEditMatches (s.sync, s.bus);
    }

    s.checkAllEnded();
}

//==============================================================================
// Review finding 3: bringing waiting changes in cleared them first, so one
// that threw (Tracktion out of memory) dropped the rest of its batch, and from
// the gate's timer nothing caught it. Nothing thrown may end the process or
// drop a change: what was waiting still waits, it's said once, and a later
// pass brings the Edit back in line with the model.
TEST_CASE ("review 3: a change that can't be brought in is said once, still waits, and is brought in on a later pass")
{
    constexpr int g3 = 55;
    commands::CommandBus bus (makeProject ({
        makeTrack ("trk-lead", "Lead", { makeClip ("clp-lead", 0, "@length 2bar\n\n1.1 E3 1/1 v100\n") }),
        makeTrack ("trk-bass", "Bass", { makeClip ("clp-bass", 0, "@length 2bar\n\n1.1 C2 1/1 v100\n") }),
        makeTrack ("trk-pad", "Pad", { makeClip ("clp-pad", 0, "@length 2bar\n\n1.1 G3 1/1 v100\n") }),
    }));

    FakeAudioDevice device;
    engine::EditSync sync (testEngine(), bus);
    const std::array<MidiRecorder*, 3> recorders { &MidiRecorder::addTo (sync.edit(), 0), &MidiRecorder::addTo (sync.edit(), 1),
                                                   &MidiRecorder::addTo (sync.edit(), 2) };
    sync.edit().dispatchPendingUpdatesSynchronously();

    std::vector<std::string> notices;
    sync.setNotices ([&notices] (const std::string& notice) { notices.push_back (notice); });

    // The pad's clip can't be brought in while `failing`.
    bool failing = true;
    int faults = 0;
    sync.setSyncFaultForTests ([&] (const std::string& id)
    {
        if (failing && id == "clp-pad")
        {
            ++faults;
            throw std::runtime_error ("Tracktion ran out of memory (a test)");
        }
    });

    SUBCASE ("during playback, from the gate's timer")
    {
        REQUIRE (timedPlay (bus, lee).ok);
        device.play (quarter); // 1.2: all three sounding

        // The bass in at once; the lead and the pad wait, and go in together:
        // the lead first, then the pad throws.
        REQUIRE (bus.execute (commands::WriteClip { "clp-bass", "@length 2bar\n" }, claude).ok);
        REQUIRE (bus.execute (commands::WriteClip { "clp-lead", "@length 2bar\n" }, claude).ok);
        REQUIRE (bus.execute (commands::WriteClip { "clp-pad", "@length 2bar\n" }, claude).ok);
        REQUIRE (sync.changesWaiting());

        for (int block = 0; block < 20; ++block)
        {
            device.play (blockSize);
            runMessages (5);
        }

        // It tries again every 0.1 s.
        runMessages (250);
        CHECK (faults >= 2);
        CHECK (sync.changesWaiting());
        REQUIRE (notices.size() == 1);
        CHECK (notices.front().find ("Tracktion ran out of memory (a test)") != std::string::npos);
    }

    SUBCASE ("while stopped, from the command")
    {
        REQUIRE (bus.execute (commands::WriteClip { "clp-bass", "@length 2bar\n" }, claude).ok);
        REQUIRE (bus.execute (commands::WriteClip { "clp-lead", "@length 2bar\n" }, claude).ok);
        CHECK (notices.empty());
        const auto result = bus.execute (commands::WriteClip { "clp-pad", "@length 2bar\n" }, claude);
        CHECK (result.ok);
        CHECK (faults == 1);
        CHECK (sync.changesWaiting());
        runMessages (250);
        CHECK (faults >= 2);
        CHECK (notices.size() == 1);

        // Play carries on, though what's waiting still can't come in.
        REQUIRE (timedPlay (bus, lee).ok);
        CHECK (bus.isPlaying() == true);
    }

    // It can again: the next try, within 0.1 s, brings the Edit back in line.
    failing = false;
    runMessages (150);
    letChangesIn (device, sync);
    letEditSettle (device, sync);
    checkEditMatches (sync, bus);
    CHECK (notices.size() == 1);

    device.play (barSamples - 10 * blockSize);
    const std::array<int, 3> notes { e3, 36, g3 };

    for (std::size_t t = 0; t < recorders.size(); ++t)
    {
        const auto events = recorders[t]->recorded();
        INFO (historyOf (notes[t], events));
        CHECK (notesLeftOn (events).empty());
    }
}

//==============================================================================
// Review finding 4: a kit's reload that threw on the loader thread set the
// catalog's report to "couldn't be loaded", which the overview says leaves
// the track silent, though the version that loaded before plays on. At 40 Hz
// (a device rate no one uses, but one the converter takes from 8 kHz), a
// sample at 8 kHz converts and one at 44.1 kHz can't.
TEST_CASE ("review 4: a kit's reload that can't be loaded says the version that loaded before plays on")
{
    Kits kits;
    kits.write ("k", { { "kick", kick, { tone (800, 0.05, 0.5f) } } }, 8000.0);
    kits.open();

    std::vector<std::string> notices;
    kits.library->setNotices ([&notices] (const std::string& notice) { notices.push_back (notice); });
    std::vector<std::unique_ptr<engine::PlayableKit>> delivered;
    const auto subscription = kits.library->subscribe ("user/k", 40.0, [&delivered] (std::unique_ptr<engine::PlayableKit> kit) { delivered.push_back (std::move (kit)); });
    kits.library->waitUntilIdle();
    REQUIRE (delivered.size() == 1);
    REQUIRE (delivered.front()->pieceOn (kick) != nullptr);
    REQUIRE (kits.catalog->find ("user/k").kit->loaded.failed.empty());

    std::this_thread::sleep_for (20ms);
    kits.write ("k", { { "kick", kick, { tone (4410, 0.05, 0.5f) } } }, 44100.0);
    kits.library->checkForChanges();
    kits.library->checkForChanges();
    kits.library->waitUntilIdle();

    // Nothing delivered: the version that loaded plays on, and says so.
    CHECK (delivered.size() == 1);
    const auto& report = kits.catalog->find ("user/k").kit->loaded;
    CHECK (report.failed.empty());
    REQUIRE_FALSE (notices.empty());
    CHECK (notices.back().find ("couldn't be loaded again") != std::string::npos);
    CHECK (notices.back().find ("libsamplerate can't convert from 44100") != std::string::npos);
    CHECK (notices.back().find ("so the version that loaded before plays on") != std::string::npos);
}
