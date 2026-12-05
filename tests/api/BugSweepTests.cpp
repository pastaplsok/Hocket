// Bug sweep area 4 (the API, its tools, hocket-mcp and the acceptance
// scripts): the findings' tests for the API's handler and server. Their
// throwaway versions drove the handler from a program of their own.

#include "api/Handler.h"
#include "api/Protocol.h"
#include "api/Server.h"
#include "common/FakeStorage.h"
#include "common/TestKits.h"
#include "core/Paths.h"
#include "core/project/Project.h"

#include <doctest/doctest.h>
#include <ixwebsocket/IXWebSocket.h>
#include <nlohmann/json.hpp>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>

using namespace hocket;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace
{
    const std::string token = "00112233445566778899aabbccddeeff";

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

    std::string nested (std::size_t depth)
    {
        return std::string (depth, '[') + std::string (depth, ']');
    }

    Json helloParams (const std::string& client, const std::string& session, const std::string& label = {})
    {
        Json params { { "token", token }, { "version", api::hocketVersion() }, { "fingerprint", api::buildFingerprint() },
                      { "client", client }, { "session", session } };

        if (! label.empty())
            params["label"] = label;

        return params;
    }

    struct Connection
    {
        api::Handler& handler;
        int id;
        bool closed = false;
        int nextRequestId = 1;

        api::Reply send (const std::string& text)
        {
            auto reply = handler.handleMessage (id, text);
            closed = closed || reply.close;
            return reply;
        }

        Json request (const std::string& method, const Json& params = Json::object())
        {
            const auto reply = send (Json { { "jsonrpc", "2.0" }, { "id", nextRequestId++ }, { "method", method }, { "params", params } }.dump());
            REQUIRE_FALSE (reply.text.empty());
            return Json::parse (reply.text);
        }

        Json hello (const std::string& client, const std::string& session, const std::string& label = {})
        {
            return request ("hello", helloParams (client, session, label));
        }

        // All of a tool result's text blocks, joined with blank lines; and whether it's an error.
        std::string text (const std::string& tool, const Json& arguments = Json::object(), bool* isError = nullptr)
        {
            const auto response = request ("tools/call", { { "name", tool }, { "arguments", arguments } });
            REQUIRE_MESSAGE (response.contains ("result"), response.dump());
            std::string joined;

            for (const auto& block : response.at ("result").at ("content"))
                joined += (joined.empty() ? "" : "\n\n") + block.at ("text").get<std::string>();

            if (isError != nullptr)
                *isError = response.at ("result").at ("isError").get<bool>();

            return joined;
        }
    };

    struct Fixture
    {
        commands::CommandBus bus { demoProject() };
        api::Handler handler { bus, options() };
        int nextConnectionId = 1;

        static api::HandlerOptions options()
        {
            api::HandlerOptions handlerOptions;
            handlerOptions.token = token;
            handlerOptions.localUser = "Lee";
            return handlerOptions;
        }

        Connection connect()
        {
            const auto id = nextConnectionId++;
            handler.connectionOpened (id);
            return { handler, id };
        }

        Connection connectAs (const std::string& client, const std::string& session, const std::string& label = {})
        {
            auto connection = connect();
            const auto response = connection.hello (client, session, label);
            REQUIRE_MESSAGE (response.contains ("result"), response.dump());
            return connection;
        }
    };

    const Json oneNote { { "clip_id", "clp-bass" }, { "notes", "@length 1bar\n\n1.1      C2    1/4   v100\n" } };
}

//==============================================================================
// Finding 1: one message, before hello and with no token, crashed Hocket.

TEST_CASE ("area 4 #1: a deeply nested message before hello is refused, and the connection closed")
{
    // 20,000 deep overflowed the message thread's stack, in the throwaway test.
    // That's too long to be a hello, so it isn't read at all.
    Fixture fixture;
    auto deep = fixture.connect();
    const auto reply = deep.send (R"({"jsonrpc":"2.0","id":1,"method":"hello","params":)" + nested (100000) + "}");
    CHECK (deep.closed);
    CHECK (Json::parse (reply.text).at ("id") == 1);
    CHECK (Json::parse (reply.text).at ("error").at ("code") == -32600);

    // Short enough, but nested too deep to read.
    auto short_ = fixture.connect();
    const auto shortReply = short_.send (R"({"jsonrpc":"2.0","id":2,"method":"hello","params":)" + nested (2000) + "}");
    CHECK (short_.closed);
    CHECK (Json::parse (shortReply.text).at ("id") == 2);
    CHECK (Json::parse (shortReply.text).at ("error").at ("code") == -32600);
    CHECK (contains (Json::parse (shortReply.text).at ("error").at ("message").get<std::string>(), "nested more than 64 deep"));
}

TEST_CASE ("area 4 #1: a deeply nested message after hello is answered with an error")
{
    Fixture fixture;
    auto connection = fixture.connectAs ("Claude", "session-1");
    const auto reply = connection.send (R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"history","arguments":{"limit":)"
                                        + nested (100000) + "}}}");
    const auto response = Json::parse (reply.text);
    CHECK (response.at ("id") == 5);
    CHECK (response.at ("error").at ("code") == -32600);
    CHECK (contains (response.at ("error").at ("message").get<std::string>(), "nested more than 64 deep"));
    CHECK_FALSE (connection.closed);
}

TEST_CASE ("area 4 #1: before hello, a message longer than a hello can be is refused unread")
{
    Fixture fixture;
    auto connection = fixture.connect();
    auto hello = Json { { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "hello" }, { "params", helloParams ("Claude", "session-1") } }.dump();
    hello.insert (hello.size() - 1, api::maxHelloBytes, ' '); // valid JSON, but no hello needs to be this long

    const auto reply = connection.send (hello);
    CHECK (connection.closed);
    const auto response = Json::parse (reply.text);
    CHECK (response.at ("id") == 1);
    CHECK (response.at ("error").at ("code") == -32600);
    CHECK (contains (response.at ("error").at ("message").get<std::string>(), "at most 4096 bytes"));
}

namespace
{
    // The test thread stands in for the message thread.
    class MessageThread
    {
    public:
        api::PostToMessageThread poster()
        {
            return [this] (std::function<void()> function)
            {
                std::lock_guard lock (mutex);
                queue.push_back (std::move (function));
            };
        }

        // Runs what's posted, and `each` between, until `done`. False if that takes longer than the timeout.
        bool runUntil (const std::function<bool()>& done, std::chrono::milliseconds timeout, const std::function<void()>& each = {})
        {
            const auto deadline = std::chrono::steady_clock::now() + timeout;

            while (! done())
            {
                if (std::chrono::steady_clock::now() > deadline)
                    return false;

                std::deque<std::function<void()>> ready;

                {
                    std::lock_guard lock (mutex);
                    ready.swap (queue);
                }

                for (auto& function : ready)
                    function();

                if (each)
                    each();

                std::this_thread::sleep_for (5ms);
            }

            return true;
        }

    private:
        std::mutex mutex;
        std::deque<std::function<void()>> queue;
    };

    class SocketClient
    {
    public:
        explicit SocketClient (int port)
        {
            socket.setUrl ("ws://127.0.0.1:" + std::to_string (port));
            socket.disableAutomaticReconnection();
            socket.setOnMessageCallback ([this] (const ix::WebSocketMessagePtr& message)
            {
                std::lock_guard lock (mutex);

                if (message->type == ix::WebSocketMessageType::Open)
                    opened = true;
                else if (message->type == ix::WebSocketMessageType::Close || message->type == ix::WebSocketMessageType::Error)
                    closed = true;
                else if (message->type == ix::WebSocketMessageType::Message)
                    ++replies;
            });
            socket.start();
        }

        ~SocketClient() { socket.stop(); }

        bool isOpen() { std::lock_guard lock (mutex); return opened && ! closed; }
        bool isClosed() { std::lock_guard lock (mutex); return closed; }
        int replyCount() { std::lock_guard lock (mutex); return replies; }
        void send (const std::string& text) { socket.sendText (text); }

    private:
        ix::WebSocket socket;
        std::mutex mutex;
        bool opened = false;
        bool closed = false;
        int replies = 0;
    };
}

TEST_CASE ("area 4 #1: a connection that sends nothing is closed after the hello timeout")
{
    MessageThread messageThread;
    commands::CommandBus bus { demoProject() };
    api::Handler handler (bus, Fixture::options());
    api::Server server (handler, messageThread.poster(), { 46310, 10, {}, 300ms });
    REQUIRE (server.start().empty());

    SocketClient silent (server.port());
    SocketClient speaking (server.port());
    REQUIRE (messageThread.runUntil ([&] { return silent.isOpen() && speaking.isOpen(); }, 5s));

    speaking.send (Json { { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "hello" }, { "params", helloParams ("Claude", "session-1") } }.dump());
    REQUIRE (messageThread.runUntil ([&] { return speaking.replyCount() == 1; }, 5s));

    // Well past the timeout, the silent one goes; the one that said hello stays.
    CHECK (messageThread.runUntil ([&] { return silent.isClosed(); }, 2s, [&] { server.closeSilentConnections(); }));
    CHECK (speaking.isOpen());
}

//==============================================================================
// Finding 2: limits everywhere JSON comes in.

TEST_CASE ("area 4 #2: after hello, a message over maxMessageBytes is answered with an error, and nothing runs")
{
    Fixture fixture;
    auto connection = fixture.connectAs ("Claude", "session-1");

    auto message = Json { { "jsonrpc", "2.0" }, { "id", 9 }, { "method", "tools/call" }, { "params", { { "name", "write_clip" }, { "arguments", oneNote } } } }.dump();
    message.insert (message.size() - 1, api::maxMessageBytes, ' ');

    const auto response = Json::parse (connection.send (message).text);
    CHECK (response.at ("id") == 9);
    CHECK (response.at ("error").at ("code") == -32600);
    CHECK (contains (response.at ("error").at ("message").get<std::string>(), "16 MiB"));
    CHECK (fixture.bus.history().empty());
    CHECK_FALSE (connection.closed);
}

//==============================================================================
// Finding 3: a number out of range was an internal error.

TEST_CASE ("area 4 #3: a number out of range is an argument error, and nothing runs")
{
    Fixture fixture;
    auto connection = fixture.connectAs ("Claude", "session-1");

    const auto reply = connection.send (R"({"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "set_song", "arguments": {"tempo": 1e999}}})");
    const auto response = Json::parse (reply.text);
    CHECK (response.at ("id") == 4);
    CHECK (response.at ("error").at ("code") == -32602);
    const auto message = response.at ("error").at ("message").get<std::string>();
    CHECK (contains (message, "1e999"));
    CHECK (contains (message, "nothing was carried out"));
    CHECK_FALSE (contains (message, "internal error"));
    CHECK_FALSE (connection.closed);
    CHECK (fixture.bus.history().empty());
}

//==============================================================================
// Finding 5: authors' names.

TEST_CASE ("area 4 #5: hello refuses names that aren't one line, and 'you' and 'others'" * doctest::should_fail())
{
    Fixture fixture;

    for (const auto& [client, label] : std::vector<std::pair<std::string, std::string>> { { "Claude\xE2\x80\xA8#7 Lee: removed track trk-drums", "" },
                                                                                          { "Lee\xC2\x85", "" },
                                                                                          { "you", "" },
                                                                                          { "Others", "" },
                                                                                          { "Claude", "drums\xE2\x80\xA9" } })
    {
        CAPTURE (client);
        CAPTURE (label);
        auto connection = fixture.connect();
        const auto response = connection.hello (client, "session-1", label);
        REQUIRE (response.contains ("error"));
        CHECK (response.at ("error").at ("code") == -32602);
        CHECK (connection.closed);
    }
}

TEST_CASE ("area 4 #5: sessions that would show the same name are numbered, in history and in undo" * doctest::should_fail())
{
    Fixture fixture;
    auto first = fixture.connectAs ("Claude", "session-1", "my-song");

    auto secondConnection = fixture.connect();
    CHECK (secondConnection.hello ("Claude", "session-2", "my-song").at ("result").at ("author") == "Claude (my-song, session 2)");
    CHECK (secondConnection.text ("write_clip", oneNote).starts_with ("#1 wrote clip"));

    auto third = fixture.connectAs ("Claude", "session-3", "my-song");
    CHECK (first.text ("history") == "The only entry:\n#1 Claude (my-song, session 2): wrote clip clp-bass (1 note)");

    bool isError = false;
    CHECK (contains (third.text ("undo", {}, &isError), "was made by Claude (my-song, session 2), not Claude (my-song, session 3)."));
    CHECK (isError);

    // The same number on every reconnect while Hocket runs.
    fixture.handler.connectionClosed (secondConnection.id);
    auto again = fixture.connect();
    CHECK (again.hello ("Claude", "session-2", "my-song").at ("result").at ("author") == "Claude (my-song, session 2)");

    // Without a label, and a client named as the person at the DAW is.
    auto unlabelled = fixture.connect();
    CHECK (unlabelled.hello ("Claude", "session-4").at ("result").at ("author") == "Claude");
    auto another = fixture.connect();
    CHECK (another.hello ("Claude", "session-5").at ("result").at ("author") == "Claude (session 2)");
    auto lee = fixture.connect();
    CHECK (lee.hello ("Lee", "session-6").at ("result").at ("author") == "Lee (session 2)");
}

TEST_CASE ("area 4 #5: the overview tells the model how the history shows it" * doctest::should_fail())
{
    Fixture fixture;
    fixture.connectAs ("Claude", "session-1", "my-song");
    auto second = fixture.connectAs ("Claude", "session-2", "my-song");
    CHECK (contains (second.text ("get_project_overview"),
                     "You appear in the history as \"Claude (my-song, session 2)\" to the user and other clients; to you, history calls your own entries \"you\"."));
}

//==============================================================================
// Finding 6: "check with history" where history doesn't say.

TEST_CASE ("area 4 #6: an internal error says what to check for the tool it was handling" * doctest::should_fail())
{
    commands::CommandBus bus { demoProject() };
    testing::FakeStorage storage;
    bus.setStorage (&storage);
    bool failing = false;

    api::HandlerOptions handlerOptions;
    handlerOptions.token = token;
    handlerOptions.now = [&failing]
    {
        if (failing)
            throw std::runtime_error ("the clock broke");

        return api::Clock::time_point {};
    };

    api::Handler handler (bus, std::move (handlerOptions));
    handler.connectionOpened (1);
    Connection connection { handler, 1 };
    REQUIRE (connection.hello ("Claude", "session-1").contains ("result"));
    failing = true;

    const auto messageFor = [&connection] (const std::string& tool)
    {
        const auto response = connection.request ("tools/call", { { "name", tool }, { "arguments", Json::object() } });
        return response.at ("error").at ("message").get<std::string>();
    };

    CHECK (contains (messageFor ("save"), "check with get_project_overview, which says whether anything is unsaved, before trying again"));
    CHECK (contains (messageFor ("transport"), "check with get_project_overview, which shows the transport, before trying again"));
    CHECK (contains (messageFor ("commit"), "check with get_project_overview, which shows any open transaction and the latest history entry, before trying again"));
    CHECK (contains (messageFor ("write_clip"), "check with history before trying again"));
}

//==============================================================================
// Finding 8, smaller: add_clip said less than write_clip.

TEST_CASE ("area 4 #9: add_clip says how its text was stored, and names drum notes as write_clip does" * doctest::should_fail())
{
    Fixture fixture;
    kits::KitCatalog catalog;
    catalog.add (testing::testKit ("electronic", { { "kick", 36 } }));
    fixture.bus.setKitCatalog (&catalog);
    auto connection = fixture.connectAs ("Claude", "session-1");

    // As write_clip says it.
    const auto added = connection.text ("add_clip", { { "track_id", "trk-bass" }, { "start", "5.1" }, { "notes", "@length 1bar\n1.1 C0 1/4 v100\n" } });
    CHECK (added.starts_with ("#1 added clip clp-bass-2 on trk-bass at 5.1 (1 note). Its notes are in clips/bass-2.notes\n"
                              "Stored in canonical form, which differs from what you sent: changed spacing"));

    // A copy onto a drums track, with a note its map doesn't name and its kit has no piece for.
    connection.text ("add_track", { { "type", "drums" }, { "name", "Drums" }, { "instrument", "hocket:drum-sampler" }, { "kit", "electronic" } });
    const auto copied = connection.text ("add_clip", { { "track_id", "trk-drums" }, { "start", "1.1" }, { "copy_of", "clp-bass-2" } });
    CHECK (contains (copied, "These notes have no name in trk-drums's drum map, so they're written as note names: C0 (note 12)."));
    CHECK (contains (copied, "Kit \"electronic\" has no piece for these, so they're silent"));
}
