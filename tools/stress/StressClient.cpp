#include "stress/StressClient.h"

#include "api/Protocol.h"
#include "api/TokenFile.h"

#include "core/notes/NotesSyntax.h"

#include <algorithm>
#include <charconv>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <thread>

namespace hocket::stress
{
namespace
{
    using Json = nlohmann::json;
    using Clock = std::chrono::steady_clock;

    constexpr auto connectTimeout = std::chrono::seconds (5);
    constexpr std::size_t maxFailuresKept = 5;

    double secondsBetween (Clock::time_point from, Clock::time_point to)
    {
        return std::chrono::duration<double> (to - from).count();
    }

    std::string firstLine (const std::string& text)
    {
        return text.substr (0, text.find ('\n'));
    }

    std::string errorMessage (const Json& response)
    {
        const auto& error = response.at ("error");
        return error.is_object() && error.contains ("message") && error.at ("message").is_string() ? error.at ("message").get<std::string>()
                                                                                                    : error.dump();
    }

    struct ToolResult
    {
        bool ok = false;                 // answered, and not an error
        std::vector<std::string> blocks; // the result's text blocks; when not ok, what went wrong
    };

    ToolResult callTool (api::Client& client, const std::string& name, const Json& arguments, std::chrono::milliseconds timeout)
    {
        const auto response = client.request ("tools/call", { { "name", name }, { "arguments", arguments } }, timeout);

        if (response.status == api::Client::Status::closed)
            return { false, { "Hocket closed the connection" } };

        if (response.status == api::Client::Status::timedOut)
            return { false, { "no answer within " + std::to_string (timeout.count()) + " ms" } };

        if (response.message.contains ("error"))
            return { false, { errorMessage (response.message) } };

        ToolResult result;
        const auto& answer = response.message.at ("result");

        for (const auto& block : answer.value ("content", Json::array()))
            if (block.is_object() && block.contains ("text") && block.at ("text").is_string())
                result.blocks.push_back (block.at ("text").get<std::string>());

        result.ok = ! answer.value ("isError", false);

        if (result.blocks.empty())
            result.blocks.emplace_back();

        return result;
    }

    // The song's time signature, from the overview's first line: "Tempo 120 BPM, 6/8 (a beat is ...". A clip's
    // positions count its beats (SPEC §4.4), so the clip is read and written in it.
    std::optional<notes::Meter> meterIn (const std::string& overview)
    {
        const auto at = overview.find ("BPM, ");

        if (at == std::string::npos)
            return {};

        const auto start = at + 5;
        const auto end = overview.find_first_of (" .(\n", start);
        return notes::parseMeter (overview.substr (start, end == std::string::npos ? std::string::npos : end - start)).value;
    }

    // The text after `before` on the line of `text` it's found on, up to the end of that line.
    std::optional<std::string> restOfLine (const std::string& text, std::string_view before, std::size_t from = 0)
    {
        const auto at = text.find (before, from);

        if (at == std::string::npos)
            return {};

        const auto start = at + before.size();
        const auto end = text.find ('\n', start);
        return text.substr (start, end == std::string::npos ? std::string::npos : end - start);
    }

    // The clip's track, from read_clip's first block: "clip clp-beat on track trk-drums \"Drums\"\n...".
    std::optional<std::string> trackIn (const std::string& details)
    {
        const auto rest = restOfLine (details, " on track ");

        if (! rest || rest->empty())
            return {};

        return rest->substr (0, rest->find (' '));
    }

    // The track's line in the overview's track list, after its ID:
    // "\"Drums\" (drums; volume 0dB, pan C, muted), devices: ..., drum map: standard, rim=37".
    std::optional<std::string> trackLine (const std::string& overview, const std::string& trackId)
    {
        // Only the track list: the kits' lines after it also start with "- ".
        const auto list = overview.find ("\nTracks, in display order:\n");

        if (list == std::string::npos)
            return {};

        const auto listEnd = overview.find ("\n\n", list + 1);
        return restOfLine (overview.substr (0, listEnd), "\n- " + trackId + " ", list);
    }

    // The track's drum map, from its line in the overview. No map (nullopt
    // inside) for a track whose line has none, as a midi track's hasn't;
    // nullopt if the track's line isn't there, or its map can't be read.
    std::optional<std::optional<notes::DrumMap>> drumMapIn (const std::string& overview, const std::string& trackId)
    {
        const auto line = trackLine (overview, trackId);

        if (! line)
            return {};

        // The track's name comes earlier on the line, so the last one is the map.
        constexpr std::string_view label = ", drum map: ";
        const auto at = line->rfind (label);

        if (at == std::string::npos)
            return std::optional<notes::DrumMap>();

        if (auto map = drumMapFromText (std::string_view (*line).substr (at + label.size())))
            return std::optional<notes::DrumMap> (std::move (*map));

        return {};
    }

    // Whether the track is muted, from its line in the overview: "(drums; volume 0dB, pan C, muted), devices: ".
    // The track's name comes first on the line and could hold anything, but
    // "), devices: " can't be in what follows it (IDs, kit names, which are
    // folder names, and drum names), so the last one ends the mix settings.
    std::optional<bool> mutedIn (const std::string& overview, const std::string& trackId)
    {
        const auto line = trackLine (overview, trackId);

        if (! line)
            return {};

        const auto devices = line->rfind ("), devices: ");
        const auto volume = devices == std::string::npos ? std::string::npos : line->rfind ("; volume ", devices);

        if (volume == std::string::npos)
            return {};

        return line->substr (volume, devices - volume).find (", muted") != std::string::npos;
    }

    // The song's end, from the overview's first line: "The song is 4 bars long, from 1.1 to 5.1.".
    std::optional<std::string> songEndIn (const std::string& overview)
    {
        const auto rest = restOfLine (overview, " long, from ");
        const auto to = rest ? rest->find (" to ") : std::string::npos;

        if (to == std::string::npos || ! rest->ends_with ("."))
            return {};

        return rest->substr (to + 4, rest->size() - to - 5);
    }

    // The clip's start, from read_clip's first block: "...\nfrom 3.1 to 4.1 (@length 1bar), ...".
    std::optional<std::string> startIn (const std::string& details)
    {
        const auto rest = restOfLine (details, "\nfrom ");
        const auto to = rest ? rest->find (" to ") : std::string::npos;

        if (to == std::string::npos || to == 0)
            return {};

        return rest->substr (0, to);
    }

    struct Call
    {
        std::string tool;
        Json arguments;
        std::string label; // for a failure: "rewrite 3", "command 3, move_clip"
    };

    // Sends options.count calls at options.perSecond, call (i) making each, and
    // records in the report how each was answered.
    void sendPaced (api::Client& client, const Options& options, Report& report, std::string_view what, const std::function<Call (int)>& call)
    {
        const auto interval = std::chrono::duration<double> (1.0 / options.perSecond);
        const auto start = Clock::now();
        auto lastAnswer = start;

        for (int i = 0; i < options.count; ++i)
        {
            const auto due = start + std::chrono::duration_cast<Clock::duration> (i * interval);
            std::this_thread::sleep_until (due);

            const auto sentAt = Clock::now();
            report.mostBehind = std::max (report.mostBehind, secondsBetween (due, sentAt));

            const auto next = call (i);
            const auto result = callTool (client, next.tool, next.arguments, options.replyTimeout);

            lastAnswer = Clock::now();
            ++report.sent;
            report.replySeconds.push_back (secondsBetween (sentAt, lastAnswer));

            // A change's result names its history entry: "#12 wrote clip ...".
            if (result.ok && result.blocks.front().starts_with ("#"))
                ++report.applied;
            else if (report.failures.size() < maxFailuresKept)
                report.failures.push_back (next.label + ": " + firstLine (result.blocks.front()));

            if (! client.isOpen())
            {
                report.error = "Hocket closed the connection after " + std::to_string (report.sent) + " " + std::string (what);
                break;
            }
        }

        report.seconds = secondsBetween (start, lastAnswer);
    }

    // Where the clip is, and whether its own track (where it started) is muted.
    struct Place
    {
        std::string track;
        std::string start;
        bool muted = false;

        bool operator== (const Place&) const = default;
    };

    // The clip's place now, from read_clip and the overview, with whether
    // ownTrack is muted (the clip's track now, if empty), and the song's end
    // if asked for; nullopt, with the error, if they can't be read.
    std::optional<Place> placeOf (api::Client& client, const Options& options, std::string& error, const std::string& ownTrack = {},
                                  std::string* songEnd = nullptr)
    {
        const auto read = callTool (client, "read_clip", { { "clip_id", options.clipId } }, options.replyTimeout);

        if (! read.ok)
        {
            error = "couldn't read clip " + options.clipId + ": " + read.blocks.front();
            return {};
        }

        const auto overview = callTool (client, "get_project_overview", Json::object(), options.replyTimeout);
        const auto track = trackIn (read.blocks.front());
        const auto start = startIn (read.blocks.front());
        const auto mutedTrack = ownTrack.empty() ? track.value_or (std::string()) : ownTrack;
        const auto muted = overview.ok && ! mutedTrack.empty() ? mutedIn (overview.blocks.front(), mutedTrack) : std::nullopt;
        const auto end = overview.ok ? songEndIn (overview.blocks.front()) : std::nullopt;

        if (! track || ! start)
            error = "couldn't read clip " + options.clipId + "'s track and start from read_clip's first block: " + firstLine (read.blocks.front());
        else if (! muted)
            error = "couldn't read whether track " + mutedTrack + " is muted from get_project_overview: " + firstLine (overview.blocks.front());
        else if (songEnd != nullptr && ! end)
            error = "couldn't read the song's end from get_project_overview: " + firstLine (overview.blocks.front());
        else
        {
            if (songEnd != nullptr)
                *songEnd = *end;

            return Place { *track, *start, *muted };
        }

        return {};
    }

    // The clip moved to --to and back, its track muted and put back, in turn (SPEC §3.3's structural changes).
    Report runStructure (api::Client& client, const Options& options)
    {
        Report report;
        std::string songEnd;
        const auto original = placeOf (client, options, report.error, {}, &songEnd);

        if (! original)
            return report;

        const auto to = options.to.empty() ? songEnd : options.to;
        report.moves = "to " + to + (options.toTrack.empty() ? std::string() : " on " + options.toTrack);
        report.startedMuted = original->muted;

        const auto move = [&options] (const std::string& start, const std::string& track)
        {
            auto arguments = Json { { "clip_id", options.clipId }, { "start", start } };

            if (! track.empty())
                arguments["track_id"] = track;

            return arguments;
        };

        const auto mute = [&original] (bool muted) { return Json { { "track_id", original->track }, { "mute", muted } }; };

        // Never a command that changes nothing: the track is muted if it wasn't, and unmuted if it was.
        sendPaced (client, options, report, "commands", [&] (int i)
        {
            const auto label = "command " + std::to_string (i + 1) + ", ";

            switch (i % 4)
            {
                case 0: return Call { "move_clip", move (to, options.toTrack), label + "move_clip" };
                case 1: return Call { "set_track", mute (! original->muted), label + "set_track" };
                case 2: return Call { "move_clip", move (original->start, original->track), label + "move_clip" };
                default: return Call { "set_track", mute (original->muted), label + "set_track" };
            }
        });

        if (! client.isOpen())
            return report;

        // What the last commands left, or any that weren't applied, put back.
        std::string error;

        if (const auto now = placeOf (client, options, error, original->track))
        {
            if (now->track != original->track || now->start != original->start)
                report.putBack += callTool (client, "move_clip", move (original->start, original->track), options.replyTimeout).ok ? 1 : 0;

            if (now->muted != original->muted)
                report.putBack += callTool (client, "set_track", mute (original->muted), options.replyTimeout).ok ? 1 : 0;
        }

        report.restored = placeOf (client, options, error, original->track) == original;
        return report;
    }

    double percentile (std::vector<double> values, double fraction)
    {
        if (values.empty())
            return 0.0;

        std::ranges::sort (values);
        return values[static_cast<std::size_t> (fraction * static_cast<double> (values.size() - 1) + 0.5)];
    }
}

//==============================================================================
std::string connect (api::Client& client, const std::filesystem::path& tokenFile, const std::string& name, const std::string& session)
{
    const auto info = api::runningInstance (tokenFile);

    if (! info)
        return "Hocket isn't running: start it with hocket-headless --play <project folder>, then try again.";

    if (const auto error = client.connect (info->port, connectTimeout); ! error.empty())
        return "couldn't connect to Hocket on port " + std::to_string (info->port) + ": " + error;

    const Json hello { { "token", info->token },
                       { "version", api::hocketVersion() },
                       { "fingerprint", api::buildFingerprint() },
                       { "client", name },
                       { "session", session } };

    const auto response = client.request ("hello", hello, connectTimeout);

    if (response.status != api::Client::Status::answered)
        return "Hocket didn't answer hello";

    if (response.message.contains ("error"))
        return "Hocket refused the connection: " + errorMessage (response.message);

    return {};
}

std::string rewriteText (const notes::Clip& original, int index, int count, bool vary, notes::Meter meter, const notes::DrumMap* drumMap)
{
    auto clip = original;
    clip.header.insert (clip.header.begin(), " hocket-stress: rewrite " + std::to_string (index + 1) + " of " + std::to_string (count));

    if (vary && index % 2 == 1)
        for (auto& note : clip.notes)
            note.pitch += note.pitch + 12 <= 127 ? 12 : -12;

    return notes::write (clip, meter, drumMap);
}

std::optional<notes::DrumMap> drumMapFromText (std::string_view text)
{
    // Note to name, so a name set on a note replaces the name it had.
    std::map<int, std::string> names;
    std::size_t index = 0;

    for (std::size_t start = 0; start <= text.size(); ++index)
    {
        const auto end = std::min (text.find (',', start), text.size());
        auto item = text.substr (start, end - start);
        start = end + 1;

        while (! item.empty() && item.front() == ' ')
            item.remove_prefix (1);

        while (! item.empty() && item.back() == ' ')
            item.remove_suffix (1);

        const auto removeName = [&names] (std::string_view name)
        {
            return std::erase_if (names, [name] (const auto& entry) { return entry.second == name; }) > 0;
        };

        // The map the changes begin from comes first, and only first.
        if (item == "standard" || item == "empty")
        {
            if (index != 0)
                return std::nullopt;

            if (item == "standard")
                names = notes::standardDrumMap().byNote();

            continue;
        }

        if (index == 0)
            return std::nullopt;

        if (item.starts_with ("-"))
        {
            if (! removeName (item.substr (1)))
                return std::nullopt;

            continue;
        }

        const auto equals = item.find ('=');

        if (equals == std::string_view::npos)
            return std::nullopt;

        const auto name = item.substr (0, equals);
        const auto noteText = item.substr (equals + 1);
        int note = -1;
        const auto [noteEnd, problem] = std::from_chars (noteText.data(), noteText.data() + noteText.size(), note);

        if (problem != std::errc() || noteEnd != noteText.data() + noteText.size() || note < 0 || note > 127 || notes::drumNameProblem (name))
            return std::nullopt;

        // A name moved to another note leaves its old one unnamed.
        removeName (name);
        names[note] = std::string (name);
    }

    notes::DrumMap map;

    for (const auto& [note, name] : names)
        map.add (name, note);

    return map;
}

Report run (api::Client& client, const Options& options)
{
    if (options.structure)
        return runStructure (client, options);

    Report report;
    const auto read = callTool (client, "read_clip", { { "clip_id", options.clipId } }, options.replyTimeout);

    // read_clip's second block is the clip's text, exactly as stored.
    if (! read.ok || read.blocks.size() < 2)
    {
        report.error = "couldn't read clip " + options.clipId + ": " + read.blocks.front();
        return report;
    }

    const auto overview = callTool (client, "get_project_overview", Json::object(), options.replyTimeout);
    const auto meter = overview.ok ? meterIn (overview.blocks.front()) : std::nullopt;

    if (! meter)
    {
        report.error = "couldn't read the song's time signature from get_project_overview: " + firstLine (overview.blocks.front());
        return report;
    }

    // On a drums track, the clip's notes are named by its drum map, which the overview shows.
    const auto trackId = trackIn (read.blocks.front());
    const auto drumMap = trackId ? drumMapIn (overview.blocks.front(), *trackId) : std::nullopt;

    if (! drumMap)
    {
        report.error = "couldn't read " + (trackId ? "track " + *trackId + "'s drum map" : "clip " + options.clipId + "'s track")
                     + " from " + (trackId ? "get_project_overview" : "read_clip's first block: " + firstLine (read.blocks.front()));
        return report;
    }

    const auto* map = drumMap->has_value() ? &**drumMap : nullptr;
    const auto& originalText = read.blocks[1];
    const auto original = notes::parse (originalText, *meter, map);

    if (! original.clip)
    {
        report.error = "couldn't parse clip " + options.clipId + "'s text: " + notes::formatDiagnostic (original.errors.front(), options.clipId);
        return report;
    }

    sendPaced (client, options, report, "rewrites",
               [&] (int i)
               {
                   return Call { "write_clip",
                                 { { "clip_id", options.clipId }, { "notes", rewriteText (*original.clip, i, options.count, options.vary, *meter, map) } },
                                 "rewrite " + std::to_string (i + 1) };
               });

    if (client.isOpen())
        report.restored = callTool (client, "write_clip", { { "clip_id", options.clipId }, { "notes", originalText } }, options.replyTimeout).ok;

    return report;
}

std::string summary (const Report& report, const Options& options)
{
    std::ostringstream text;
    text.setf (std::ios::fixed);
    text.precision (1);

    if (! report.error.empty() && report.sent == 0)
        return report.error + "\n";

    const auto* what = options.structure ? "command" : "rewrite";

    if (options.structure)
        text << "Moved " << options.clipId << " " << report.moves << " and back, and " << (report.startedMuted ? "unmuted and muted" : "muted and unmuted")
             << " its track, " << report.sent << " commands in " << report.seconds << " s (" << options.perSecond << " a second asked for).\n";
    else
        text << "Rewrote " << options.clipId << " " << report.sent << " times in " << report.seconds << " s (" << options.perSecond << " a second asked for).\n";

    if (report.applied == report.sent)
        text << "All " << report.applied << " were applied, each a history entry.\n";
    else
        text << report.applied << " of " << report.sent << " were applied. The first that weren't:\n";

    for (const auto& failure : report.failures)
        text << "  " << failure << "\n";

    text.precision (2);
    text << "Answers took " << percentile (report.replySeconds, 0.5) * 1000.0 << " ms (median), " << percentile (report.replySeconds, 0.95) * 1000.0
         << " ms (95th percentile), " << percentile (report.replySeconds, 1.0) * 1000.0 << " ms at most.\n";

    // A send is late when the answer to the one before took longer than the interval.
    if (report.mostBehind < 0.5 / options.perSecond)
        text << "Every " << what << " went out on schedule (" << report.mostBehind * 1000.0 << " ms behind at most).\n";
    else
        text << "Some " << what << "s went out late, waiting for answers to the ones before: up to " << report.mostBehind * 1000.0 << " ms behind schedule.\n";

    if (! report.error.empty())
        text << "Stopped early: " << report.error << ".\n";

    if (! options.structure)
        text << (report.restored ? "The clip is back as it was (one more history entry).\n" : "The clip couldn't be put back as it was.\n");
    else if (! report.restored)
        text << "The clip and its track couldn't be put back as they were.\n";
    else if (report.putBack == 0)
        text << "The clip and its track are as they were.\n";
    else
        text << "The clip and its track are as they were (" << report.putBack << " more history " << (report.putBack == 1 ? "entry" : "entries") << ").\n";
    return text.str();
}
}
