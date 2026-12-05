// Bug sweep area 4 (the API, its tools, hocket-mcp and the acceptance
// scripts): the findings' tests for hocket-mcp's bridge, against a real API
// server running as hocket-headless runs it (FakeHocket). Their throwaway
// versions fed hocket-mcp.exe lines on stdin.

#include "api/Protocol.h"
#include "common/FakeHocket.h"
#include "common/TemporaryFolder.h"
#include "core/Paths.h"
#include "core/project/Project.h"
#include "mcp/Bridge.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <sstream>

using namespace hocket;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace
{
    // The bridge tests' ports, from 46320; BridgeTests.cpp's run one at a time, as these do.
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

    struct Fixture
    {
        testing::TemporaryFolder folder { testing::unicodeName };
        std::filesystem::path tokenFile = folder.path / pathFromUtf8 ("api.json");

        mcp::BridgeOptions options()
        {
            mcp::BridgeOptions bridgeOptions;
            bridgeOptions.tokenFile = tokenFile;
            bridgeOptions.label = "drums";
            bridgeOptions.session = "test-session";
            bridgeOptions.connectTimeout = 1s;
            return bridgeOptions;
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
            REQUIRE (request ("initialize", { { "protocolVersion", "2025-11-25" },
                                              { "capabilities", Json::object() },
                                              { "clientInfo", { { "name", "claude-code" }, { "version", "1.0" } } } })
                         .contains ("result"));
        }

        Json call (const std::string& tool, const Json& arguments = Json::object())
        {
            const auto response = request ("tools/call", { { "name", tool }, { "arguments", arguments } });
            REQUIRE_MESSAGE (response.contains ("result"), response.dump());
            return response.at ("result");
        }

        std::string text (const std::string& tool, const Json& arguments = Json::object())
        {
            std::string joined;
            const auto result = call (tool, arguments); // kept: a range-for over a temporary's member would dangle

            for (const auto& block : result.at ("content"))
                joined += (joined.empty() ? "" : "\n\n") + block.at ("text").get<std::string>();

            return joined;
        }
    };

    // The reply to a message sent as it is, parsed.
    Json replyTo (mcp::Bridge& bridge, std::string_view message)
    {
        const auto reply = bridge.handleMessage (message);
        REQUIRE_FALSE (reply.empty());
        return Json::parse (reply);
    }

    std::string nested (std::size_t depth)
    {
        return std::string (depth, '[') + std::string (depth, ']');
    }

    const Json oneNote { { "clip_id", "clp-bass" }, { "notes", "@length 1bar\n\n1.1      C2    1/4   v100\n" } };
}

//==============================================================================
// Finding 2 and 3: hocket-mcp ended on input it parsed but couldn't handle.

TEST_CASE ("area 4 #3: the bridge answers a number out of range as an argument error, and goes on")
{
    Fixture fixture;
    mcp::Bridge bridge (fixture.options());
    Json response;
    CHECK_NOTHROW (response = replyTo (bridge, R"({"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "set_song", "arguments": {"tempo": 1e999}}})"));
    CHECK (response.at ("id") == 4);
    CHECK (response.at ("error").at ("code") == -32602);
    CHECK (contains (response.at ("error").at ("message").get<std::string>(), "1e999"));

    CHECK (replyTo (bridge, R"({"jsonrpc": "2.0", "id": 5, "method": "ping"})").contains ("result"));
}

TEST_CASE ("area 4 #2: the bridge answers a message nested too deep with an error")
{
    // 100,000 deep overflowed hocket-mcp's stack, in the throwaway test.
    Fixture fixture;
    mcp::Bridge bridge (fixture.options());
    const auto response = replyTo (bridge, R"({"jsonrpc": "2.0", "id": 6, "method": "ping", "params": )" + nested (100000) + "}");
    CHECK (response.at ("id") == 6);
    CHECK (response.at ("error").at ("code") == -32600);
}

TEST_CASE ("area 4 #2: the bridge refuses a message over maxMessageBytes")
{
    Fixture fixture;
    mcp::Bridge bridge (fixture.options());
    auto message = std::string (R"({"jsonrpc": "2.0", "id": 7, "method": "ping"})");
    message.insert (message.size() - 1, api::maxMessageBytes, ' ');

    const auto response = replyTo (bridge, message);
    CHECK (response.at ("id") == 7);
    CHECK (response.at ("error").at ("code") == -32600);
    CHECK (contains (response.at ("error").at ("message").get<std::string>(), "16 MiB"));
}

TEST_CASE ("area 4 #2: the bridge keeps at most maxBytes of a line in memory")
{
    std::istringstream in ("abc\n0123456789ABCDEF\nxyz");
    std::string line;

    CHECK (mcp::readMessageLine (in, line, 10) == mcp::LineRead::line);
    CHECK (line == "abc");
    CHECK (mcp::readMessageLine (in, line, 10) == mcp::LineRead::tooLong);
    CHECK (line == "0123456789");
    CHECK (mcp::readMessageLine (in, line, 10) == mcp::LineRead::line);
    CHECK (line == "xyz");
    CHECK (mcp::readMessageLine (in, line, 10) == mcp::LineRead::end);
}

//==============================================================================
// Finding 5: authors' names.

TEST_CASE ("area 4 #5: names the bridge passes on are one line, and never 'you' or 'others'" * doctest::should_fail())
{
    CHECK (mcp::fitName ("Claude\xE2\x80\xA8#7 Lee") == "Claude#7 Lee");
    CHECK (mcp::fitName ("Lee\xC2\x85") == "Lee");
    CHECK (mcp::authorName ("you") == "MCP client");
    CHECK (mcp::authorName ("Others") == "MCP client");
}

//==============================================================================
// Finding 6: "check with history" where history doesn't say.

TEST_CASE ("area 4 #6: a call Hocket doesn't answer in time says what to check for that tool" * doctest::should_fail())
{
    Fixture fixture;
    testing::FakeHocket hocket (fixture.tokenFile, testPort, demoProject());
    auto options = fixture.options();
    options.replyTimeout = 300ms;
    mcp::Bridge bridge (std::move (options));
    Client client { bridge };
    client.initialize();
    client.call ("history"); // connected

    hocket.pause (true);
    CHECK (client.text ("save") == "Hocket didn't answer within 1 second. It may or may not have carried out the call, so check with "
                                   "get_project_overview, which says whether anything is unsaved, before trying again.");
    CHECK (contains (client.text ("transport", { { "action", "play" } }), "so check with get_project_overview, which shows the transport, before trying again."));
    CHECK (contains (client.text ("write_clip", oneNote), "so check with history before trying again."));
    CHECK (client.text ("read_clip", { { "clip_id", "clp-bass" } }) == "Hocket didn't answer within 1 second.");
    hocket.pause (false);
}

//==============================================================================
// Finding 7: a note about an interrupted transaction could be lost.

TEST_CASE ("area 4 #7: what a late answer says reaches the model with the next result" * doctest::should_fail())
{
    Fixture fixture;
    testing::FakeHocket hocket (fixture.tokenFile, testPort, demoProject(), 1s);
    auto options = fixture.options();
    options.replyTimeout = 300ms;
    mcp::Bridge bridge (std::move (options));
    Client client { bridge };
    client.initialize();

    client.call ("begin_transaction", { { "name", "wrote bridge" } });
    client.call ("write_clip", oneNote);

    // Idle long enough that Hocket closes the transaction, and tells the next result.
    std::this_thread::sleep_for (1200ms);
    hocket.checkIdle();

    // That result comes too late, so the bridge stops waiting for it.
    hocket.pause (true);
    CHECK (contains (client.text ("history"), "Hocket didn't answer within 1 second."));
    hocket.pause (false);

    const auto next = client.text ("list_saves");
    CHECK (contains (next, "Note: after 1 second with no request from you, your transaction \"wrote bridge\" was closed; its edits are #1 \"wrote bridge (interrupted)\""));

    // Said once.
    CHECK_FALSE (contains (client.text ("list_saves"), "wrote bridge"));
}

TEST_CASE ("area 4 #7: a change answered late is said to have been carried out, with the next result" * doctest::should_fail())
{
    Fixture fixture;
    testing::FakeHocket hocket (fixture.tokenFile, testPort, demoProject());
    auto options = fixture.options();
    options.replyTimeout = 300ms;
    mcp::Bridge bridge (std::move (options));
    Client client { bridge };
    client.initialize();
    client.call ("history"); // connected

    hocket.pause (true);
    CHECK (contains (client.text ("write_clip", oneNote), "It may or may not have carried out the call"));
    hocket.pause (false);

    CHECK (client.text ("history") == "The only entry:\n#1 you: wrote clip clp-bass (1 note)\n\n"
                                      "Note: your earlier write_clip call, which Hocket didn't answer in time, was carried out after all: "
                                      "#1 wrote clip clp-bass (1 note)");
}

//==============================================================================
// Finding 8, smaller: the first call after a restart went through before the model heard.

TEST_CASE ("area 4 #8: after Hocket restarts, a call that would change something is refused once; a read goes through" * doctest::should_fail())
{
    Fixture fixture;
    mcp::Bridge bridge (fixture.options());
    Client client { bridge };
    client.initialize();

    std::optional<testing::FakeHocket> hocket;
    hocket.emplace (fixture.tokenFile, testPort, demoProject());
    client.call ("write_clip", oneNote);
    hocket.reset();
    hocket.emplace (fixture.tokenFile, testPort, demoProject());

    const auto refused = client.call ("write_clip", oneNote);
    CHECK (refused.at ("isError") == true);
    const auto text = refused.at ("content")[0].at ("text").get<std::string>();
    CHECK (contains (text, "Hocket has restarted since your last call"));
    CHECK (contains (text, "this call wasn't sent"));
    CHECK (contains (text, "get_project_overview"));
    CHECK (contains (client.text ("history"), "The history is empty"));

    // Once: the same call again goes through.
    CHECK (contains (client.text ("write_clip", oneNote), "#1 wrote clip"));

    // A read after a restart goes through, with the note; so does transport with no arguments.
    hocket.reset();
    hocket.emplace (fixture.tokenFile, testPort, demoProject());
    const auto read = client.text ("transport");
    CHECK (contains (read, "Transport:"));
    CHECK (contains (read, "Note: Hocket has restarted since your last call"));
}
