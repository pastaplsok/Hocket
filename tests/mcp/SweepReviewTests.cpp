// The review of bug sweep area 4's PR (#4, 2026-12-05): its throwaway tests
// that are worth keeping, and its findings' tests, for hocket-mcp's bridge
// against a real API server (FakeHocket). The fixes' tests came in failing
// (should_fail).
//
// Kept from the throwaway tests: what a restart refuses and when, what late
// answers say after many timeouts, and how sessions are numbered across a
// bridge's restart and Hocket's.

#include "api/Protocol.h"
#include "common/FakeHocket.h"
#include "common/TemporaryFolder.h"
#include "core/Paths.h"
#include "core/project/Project.h"
#include "mcp/Bridge.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <optional>

using namespace hocket;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace
{
    // The bridge tests' ports, from 46320; one test runs at a time.
    constexpr int testPort = 46320;

    project::Project demoProject()
    {
        auto loaded = project::load (pathFromUtf8 (HOCKET_EXAMPLES_DIR "/m0-demo"));
        REQUIRE (loaded.project);
        return std::move (*loaded.project);
    }

    bool contains (const std::string& text, std::string_view part)
    {
        return text.find (part) != std::string::npos;
    }

    int count (const std::string& text, std::string_view part)
    {
        int found = 0;

        for (auto at = text.find (part); at != std::string::npos; at = text.find (part, at + 1))
            ++found;

        return found;
    }

    struct Setup
    {
        testing::TemporaryFolder folder { testing::unicodeName };
        std::filesystem::path tokenFile = folder.path / pathFromUtf8 ("api.json");
        std::vector<std::string> log;

        mcp::BridgeOptions options (const std::string& session, std::chrono::milliseconds replyTimeout = 30s)
        {
            mcp::BridgeOptions bridgeOptions;
            bridgeOptions.tokenFile = tokenFile;
            bridgeOptions.label = "my-song";
            bridgeOptions.session = session;
            bridgeOptions.connectTimeout = 1s;
            bridgeOptions.replyTimeout = replyTimeout;
            bridgeOptions.log = [this, session] (const std::string& line) { log.push_back (session + ": " + line); };
            return bridgeOptions;
        }

        // The name the session's bridge last connected as, as Hocket's hello gave it.
        std::string connectedAs (const std::string& session) const
        {
            for (auto line = log.rbegin(); line != log.rend(); ++line)
                if (line->starts_with (session + ": connected") && line->find (" as ") != std::string::npos)
                    return line->substr (line->find (" as ") + 4);

            return "(never)";
        }
    };

    struct Client
    {
        mcp::Bridge& bridge;
        int nextId = 1;

        Json request (const std::string& method, const Json& params = Json::object())
        {
            const auto reply = bridge.handleMessage (Json { { "jsonrpc", "2.0" }, { "id", nextId++ }, { "method", method }, { "params", params } }.dump());
            REQUIRE_FALSE (reply.empty());
            return Json::parse (reply);
        }

        void initialize()
        {
            REQUIRE (request ("initialize", { { "protocolVersion", "2025-11-25" }, { "capabilities", Json::object() },
                                              { "clientInfo", { { "name", "claude-code" }, { "version", "1.0" } } } })
                         .contains ("result"));
        }

        // A result's text blocks, joined; "[error] " in front for a tool error.
        std::string text (const std::string& tool, const Json& arguments = Json::object())
        {
            const auto response = request ("tools/call", { { "name", tool }, { "arguments", arguments } });
            REQUIRE_MESSAGE (response.contains ("result"), response.dump());
            const auto result = response.at ("result");
            std::string joined = result.at ("isError").get<bool>() ? "[error] " : "";

            for (const auto& block : result.at ("content"))
                joined += (joined.empty() || joined == "[error] " ? "" : "\n\n") + block.at ("text").get<std::string>();

            return joined;
        }
    };

    Json note (int velocity)
    {
        return { { "clip_id", "clp-bass" }, { "notes", "@length 1bar\n\n1.1      C2    1/4   v" + std::to_string (velocity) + "\n" } };
    }

    const std::string restartNote = "Hocket has restarted since your last call";
}

//==============================================================================
TEST_CASE ("review: after a restart, a read carries the note and the next change goes through; each restart refuses one change once")
{
    Setup setup;
    mcp::Bridge bridge (setup.options ("s1"));
    Client client { bridge };
    client.initialize();

    std::optional<testing::FakeHocket> hocket;
    hocket.emplace (setup.tokenFile, testPort, demoProject());
    CHECK (contains (client.text ("write_clip", note (61)), "#1 wrote clip"));

    hocket.reset();
    hocket.emplace (setup.tokenFile, testPort, demoProject());
    CHECK (contains (client.text ("read_clip", { { "clip_id", "clp-bass" } }), "Note: " + restartNote));
    CHECK (contains (client.text ("write_clip", note (62)), "#1 wrote clip"));

    for (int restart = 0; restart < 2; ++restart)
    {
        CAPTURE (restart);
        hocket.reset();
        hocket.emplace (setup.tokenFile, testPort, demoProject());
        const auto refused = client.text ("write_clip", note (63));
        CHECK (refused.starts_with ("[error] " + restartNote));
        CHECK (contains (client.text ("write_clip", note (63)), "#1 wrote clip"));
        CHECK (contains (client.text ("write_clip", note (64)), "#2 wrote clip"));
    }

    // A read Hocket refuses for its arguments still carries the note.
    hocket.reset();
    hocket.emplace (setup.tokenFile, testPort, demoProject());
    const auto badRead = client.text ("read_clip", { { "clip_id", 7 } });
    CHECK (badRead.starts_with ("[error] "));
    CHECK (contains (badRead, "Note: " + restartNote));
    CHECK (contains (client.text ("write_clip", note (65)), "#1 wrote clip"));
}

TEST_CASE ("review: a restart's refusal isn't used up by a hello Hocket doesn't answer in time")
{
    Setup setup;
    mcp::Bridge bridge (setup.options ("s1", 300ms));
    Client client { bridge };
    client.initialize();

    std::optional<testing::FakeHocket> hocket;
    hocket.emplace (setup.tokenFile, testPort, demoProject());
    client.text ("history");

    hocket.reset();
    hocket.emplace (setup.tokenFile, testPort, demoProject());
    hocket->pause (true);
    CHECK (contains (client.text ("history"), "didn't answer"));
    hocket->pause (false);
    CHECK (client.text ("write_clip", note (61)).starts_with ("[error] " + restartNote));
}

TEST_CASE ("review: after many calls go unanswered in time, Hocket carries them all out, and the next result says so of each change")
{
    Setup setup;
    testing::FakeHocket hocket (setup.tokenFile, testPort, demoProject());
    mcp::Bridge bridge (setup.options ("s1", 300ms));
    Client client { bridge };
    client.initialize();
    client.text ("history");

    // A read's late answer is left out: what it said is stale.
    hocket.pause (true);
    CHECK (contains (client.text ("read_clip", { { "clip_id", "clp-bass" } }), "didn't answer"));
    hocket.pause (false);
    CHECK_FALSE (contains (client.text ("list_saves"), "earlier"));

    hocket.pause (true);

    for (int i = 0; i < 12; ++i)
        CHECK (contains (client.text ("write_clip", note (60 + i)), "It may or may not have carried out the call"));

    client.text ("undo");
    client.text ("save");
    hocket.pause (false);
    std::this_thread::sleep_for (300ms);

    const auto next = client.text ("get_project_overview");
    CHECK (count (next, "Note: your earlier write_clip call, which Hocket didn't answer in time, was carried out after all") == 12);
    CHECK (contains (next, "Note: your earlier undo call, which Hocket didn't answer in time, was carried out after all: undid #12"));
    CHECK (contains (next, "Note: your earlier save call, which Hocket didn't answer in time, was answered after all, with an error"));
    CHECK (contains (client.text ("history", { { "limit", 1 } }), "of 11 entries"));
}

TEST_CASE ("review: a change unanswered in time, then a restart: the next change is refused for the restart, with no late note")
{
    Setup setup;
    mcp::Bridge bridge (setup.options ("s1", 300ms));
    Client client { bridge };
    client.initialize();

    std::optional<testing::FakeHocket> hocket;
    hocket.emplace (setup.tokenFile, testPort, demoProject());
    client.text ("history");
    hocket->pause (true);
    CHECK (contains (client.text ("write_clip", note (61)), "check with history"));
    hocket.reset();
    hocket.emplace (setup.tokenFile, testPort, demoProject());

    const auto refused = client.text ("write_clip", note (62));
    CHECK (refused.starts_with ("[error] " + restartNote));
    CHECK_FALSE (contains (refused, "earlier"));
}

TEST_CASE ("review: sessions are numbered across a bridge's restart, and afresh when Hocket restarts, in the order they say hello")
{
    Setup setup;
    std::optional<testing::FakeHocket> hocket;
    hocket.emplace (setup.tokenFile, testPort, demoProject());

    mcp::Bridge first (setup.options ("one"));
    Client one { first };
    one.initialize();
    one.text ("history");

    std::optional<mcp::Bridge> second;
    second.emplace (setup.options ("two"));
    Client two { *second };
    two.initialize();
    two.text ("history");

    CHECK (setup.connectedAs ("one") == "\"Claude (my-song)\"");
    CHECK (setup.connectedAs ("two") == "\"Claude (my-song, session 2)\"");

    // The second bridge restarts, as when Claude Code starts it again: a new session.
    second.reset();
    second.emplace (setup.options ("three"));
    Client three { *second };
    three.initialize();
    three.text ("history");
    CHECK (setup.connectedAs ("three") == "\"Claude (my-song, session 3)\"");

    // Hocket restarts, and the restarted bridge happens to say hello first.
    hocket.reset();
    hocket.emplace (setup.tokenFile, testPort, demoProject());
    three.text ("history");
    one.text ("history");
    CHECK (setup.connectedAs ("three") == "\"Claude (my-song)\"");
    CHECK (setup.connectedAs ("one") == "\"Claude (my-song, session 2)\"");
}

//==============================================================================
// Findings 1, 8 and 9 in the bridge.

TEST_CASE ("review #1: the bridge takes invisible characters and spaces at either end out of a client's own name" * doctest::should_fail())
{
    CHECK (mcp::authorName ("Cursor\xE2\x80\x8B") == "Cursor");
    CHECK (mcp::authorName (" \xE2\x80\xAE" "Cursor ") == "Cursor");
    CHECK (mcp::authorName ("you\xE2\x80\x8B") == "MCP client");
    CHECK (mcp::authorName ("YOU\xEF\xB8\x8F") == "MCP client");
    CHECK (mcp::fitName ("my-song\xE2\x81\xA0") == "my-song");
}

TEST_CASE ("review #8: the bridge refuses a message with more JSON values than maxMessageValues before reading it" * doctest::should_fail())
{
    Setup setup;
    mcp::Bridge bridge (setup.options ("s1"));
    std::string many = "[";
    while (many.size() < api::maxMessageBytes - 1000)
        many += "{},";
    many.back() = ']';

    const auto start = std::chrono::steady_clock::now();
    const auto reply = Json::parse (bridge.handleMessage (R"({"jsonrpc":"2.0","id":4,"method":"ping","params":{"x":)" + many + "}}"));
    const auto took = std::chrono::steady_clock::now() - start;

    REQUIRE (reply.contains ("error"));
    CHECK (reply.at ("id") == 4);
    CHECK (contains (reply.at ("error").at ("message").get<std::string>(), "more than 100000 values"));
    CHECK (took < 300ms);
}

TEST_CASE ("review #9: the bridge's errors quote a bad value cut to a few dozen characters, with its length" * doctest::should_fail())
{
    Setup setup;
    mcp::Bridge bridge (setup.options ("s1"));
    Client client { bridge };
    client.initialize();
    const std::string huge (1'000'000, 'x');

    CHECK (bridge.handleMessage (R"({"jsonrpc":"2.0","id":2,"method":")" + huge + R"("})").size() < 500);
    CHECK (bridge.handleMessage (Json { { "jsonrpc", "2.0" }, { "id", 3 }, { "method", "tools/call" }, { "params", { { "name", huge } } } }.dump()).size() < 500);
    CHECK (bridge.handleMessage (R"({"jsonrpc":"2.0","id":4,"method":"ping","x":1)" + std::string (1'000'000, '0') + "}").size() < 500);
}
