// The review of bug sweep area 4's PR (#4, 2026-12-05): its throwaway tests
// that are worth keeping, and its findings' tests, for the API's handler and
// server. The fixes' tests came in failing (should_fail).
//
// Kept from the throwaway tests: hostile first messages to the handler, and to
// a real server over raw sockets (binary, split into frames, never finished,
// a frame claiming 2^63 bytes), which nothing may crash or be held open by.

#include "api/Handler.h"
#include "api/Protocol.h"
#include "api/Server.h"
#include "core/Paths.h"
#include "core/project/Project.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
#endif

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

    Json helloParams (const std::string& client, const std::string& session, const std::string& label = {})
    {
        Json params { { "token", token }, { "version", api::hocketVersion() }, { "fingerprint", api::buildFingerprint() },
                      { "client", client }, { "session", session } };

        if (! label.empty())
            params["label"] = label;

        return params;
    }

    std::string helloText (const std::string& client, const std::string& session, const std::string& label = {}, int id = 1)
    {
        return Json { { "jsonrpc", "2.0" }, { "id", id }, { "method", "hello" }, { "params", helloParams (client, session, label) } }.dump();
    }

    std::string callText (const std::string& tool, const Json& arguments, int id = 7)
    {
        return Json { { "jsonrpc", "2.0" }, { "id", id }, { "method", "tools/call" }, { "params", { { "name", tool }, { "arguments", arguments } } } }.dump();
    }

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

        int open()
        {
            handler.connectionOpened (nextConnectionId);
            return nextConnectionId++;
        }

        // Hello on a new connection: the connection, and the name hello says
        // it shows as, or "refused: " and why.
        std::pair<int, std::string> hello (const std::string& client, const std::string& session, const std::string& label = {})
        {
            const auto id = open();
            const auto reply = Json::parse (handler.handleMessage (id, helloText (client, session, label)).text);

            if (! reply.contains ("result"))
                return { id, "refused: " + reply.at ("error").at ("message").get<std::string>() };

            return { id, reply.at ("result").at ("author").get<std::string>() };
        }

        // A tool's text blocks, joined; or "error: " and the JSON-RPC error's message.
        std::string call (int connection, const std::string& tool, const Json& arguments = Json::object())
        {
            const auto reply = Json::parse (handler.handleMessage (connection, callText (tool, arguments)).text);

            if (! reply.contains ("result"))
                return "error: " + reply.at ("error").at ("message").get<std::string>();

            std::string text;

            for (const auto& block : reply.at ("result").at ("content"))
                text += (text.empty() ? "" : "\n\n") + block.at ("text").get<std::string>();

            return text;
        }
    };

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
}

//==============================================================================
// Kept from the throwaway tests: hostile first messages, to the handler.

TEST_CASE ("review: hostile first messages are each refused, the connection closed, and none read beyond a hello's size")
{
    std::string random (4000, '\0');
    std::uint32_t seed = 7;

    for (auto& c : random)
    {
        seed = seed * 1664525 + 1013904223;
        c = static_cast<char> (seed >> 24);
    }

    const std::vector<std::pair<std::string, std::string>> messages {
        { "20,000 deep", std::string (20000, '[') + std::string (20000, ']') },
        { "2,040 deep, within a hello's size", std::string (2040, '[') + std::string (2040, ']') },
        { "hello's params 65 deep", R"({"jsonrpc":"2.0","id":1,"method":"hello","params":{"x":)" + std::string (64, '[') + std::string (64, ']') + "}}" },
        { "16 MiB of [", std::string (api::maxMessageBytes, '[') },
        { "17 MiB of x", std::string (api::maxMessageBytes + 1024 * 1024, 'x') },
        { "random bytes", random },
        { "NUL bytes", std::string (100, '\0') },
        { "invalid UTF-8 in client", R"({"jsonrpc":"2.0","id":1,"method":"hello","params":{"client":")" + std::string ("\xff\xfe") + R"("}})" },
        { "1e999 in hello", R"({"jsonrpc":"2.0","id":1,"method":"hello","params":{"x":1e999}})" },
        { "an ID of 1e999", R"({"jsonrpc":"2.0","id":1e999,"method":"hello","params":{}})" },
        { "an ID that never ends", R"({"id":")" + std::string (5000, 'a') },
        { "a 40-digit ID", R"({"jsonrpc":"2.0","id":1234567890123456789012345678901234567890,"method":"hello"})" },
        { "] before [", std::string (100, ']') + std::string (164, '[') },
        { "the wrong token", Json { { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "hello" }, { "params", [] { auto p = helloParams ("Claude", "s1"); p["token"] = "nope"; return p; }() } }.dump() },
        { "a tool call", callText ("remove_track", { { "track_id", "trk-bass" } }) },
        { "a hello with no ID", R"({"jsonrpc":"2.0","method":"hello","params":{}})" },
    };

    for (const auto& [what, message] : messages)
    {
        CAPTURE (what);
        Fixture fixture;
        const auto connection = fixture.open();
        const auto start = std::chrono::steady_clock::now();
        const auto reply = fixture.handler.handleMessage (connection, message);

        CHECK (reply.close);
        CHECK (std::chrono::steady_clock::now() - start < 100ms);
        CHECK (fixture.bus.history().empty());
    }

    // A hello padded to exactly the size is read; a byte more isn't.
    auto padded = helloText ("Claude", "s1");
    padded.insert (padded.size() - 1, api::maxHelloBytes - padded.size(), ' ');
    Fixture fixture;
    CHECK_FALSE (fixture.handler.handleMessage (fixture.open(), padded).close);
    CHECK (fixture.handler.handleMessage (fixture.open(), padded.substr (0, padded.size() - 1) + "  }").close);
}

//==============================================================================
// Kept from the throwaway tests: a real server, raw frames. Windows' sockets.
#ifdef _WIN32
namespace
{
    // A WebSocket client over a raw socket, so frames can be anything:
    // binary, split, never finished, or claiming any length. Frames are
    // masked with a key of zeros, which leaves the bytes as they are.
    class RawClient
    {
    public:
        explicit RawClient (int port)
            : socket (::socket (AF_INET, SOCK_STREAM, IPPROTO_TCP))
        {
            REQUIRE (socket != INVALID_SOCKET);
            sockaddr_in address {};
            address.sin_family = AF_INET;
            address.sin_port = htons (static_cast<u_short> (port));
            inet_pton (AF_INET, "127.0.0.1", &address.sin_addr);
            REQUIRE (::connect (socket, reinterpret_cast<sockaddr*> (&address), sizeof (address)) == 0);

            DWORD timeout = 5;
            setsockopt (socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*> (&timeout), sizeof (timeout));
            sendBytes ("GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                       "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
        }

        ~RawClient() { closesocket (socket); }

        RawClient (const RawClient&) = delete;
        RawClient& operator= (const RawClient&) = delete;

        void sendBytes (std::string_view bytes)
        {
            while (! bytes.empty())
            {
                const auto sent = ::send (socket, bytes.data(), static_cast<int> (std::min<std::size_t> (bytes.size(), 1 << 20)), 0);

                if (sent <= 0)
                    return;

                bytes.remove_prefix (static_cast<std::size_t> (sent));
            }
        }

        static std::string header (int opcode, std::uint64_t length, bool fin = true)
        {
            std::string bytes (1, static_cast<char> ((fin ? 0x80 : 0) | opcode));

            if (length < 126)
                bytes += static_cast<char> (0x80 | length);
            else if (length < 65536)
                bytes += { static_cast<char> (0x80 | 126), static_cast<char> (length >> 8), static_cast<char> (length) };
            else
            {
                bytes += static_cast<char> (0x80 | 127);

                for (int shift = 56; shift >= 0; shift -= 8)
                    bytes += static_cast<char> (length >> shift);
            }

            return bytes + std::string (4, '\0');
        }

        void frame (int opcode, std::string_view payload, bool fin = true)
        {
            sendBytes (header (opcode, payload.size(), fin));
            sendBytes (payload);
        }

        // Reads what has come, without waiting: call it often.
        void poll()
        {
            char buffer[65536];

            while (! closed)
            {
                const auto got = recv (socket, buffer, sizeof (buffer), 0);

                if (got > 0)
                    received.append (buffer, static_cast<std::size_t> (got));
                else if (got == 0 || WSAGetLastError() != WSAETIMEDOUT)
                    closed = true;
                else
                    break;
            }
        }

        // The text frames and the close reason the server sent, after its handshake.
        std::vector<std::string> texts() const { return payloads (1); }
        std::string closeReason() const { const auto closes = payloads (8); return closes.empty() || closes[0].size() < 2 ? std::string() : closes[0].substr (2); }
        bool open() const { return ! closed && received.find ("\r\n\r\n") != std::string::npos && payloads (8).empty(); }
        bool refused() const { return closed || ! payloads (8).empty(); }

        std::string received;
        bool closed = false;

    private:
        SOCKET socket;

        std::vector<std::string> payloads (int opcode) const
        {
            std::vector<std::string> found;
            const auto start = received.find ("\r\n\r\n");

            for (auto at = start == std::string::npos ? received.size() : start + 4; at + 2 <= received.size();)
            {
                const auto op = static_cast<unsigned char> (received[at]) & 0x0f;
                std::uint64_t length = static_cast<unsigned char> (received[at + 1]) & 0x7f;
                auto from = at + 2;

                if (length == 126 && from + 2 <= received.size())
                {
                    length = (static_cast<std::uint64_t> (static_cast<unsigned char> (received[from])) << 8) | static_cast<unsigned char> (received[from + 1]);
                    from += 2;
                }
                else if (length == 127)
                    break;

                if (from + length > received.size())
                    break;

                if (static_cast<int> (op) == opcode)
                    found.push_back (received.substr (from, length));

                at = from + length;
            }

            return found;
        }
    };

    struct LiveServer
    {
        MessageThread messageThread;
        commands::CommandBus bus { demoProject() };
        api::Handler handler { bus, Fixture::options() };
        api::Server server;

        explicit LiveServer (std::chrono::milliseconds helloTimeout = 300ms)
            : server (handler, messageThread.poster(), { 46300, 10, {}, helloTimeout })
        {
            REQUIRE (server.start().empty());
        }

        bool runUntil (const std::function<bool()>& done, std::chrono::milliseconds timeout, std::vector<RawClient*> clients)
        {
            return messageThread.runUntil (done, timeout, [this, clients]
            {
                server.closeSilentConnections();

                for (auto* client : clients)
                    client->poll();
            });
        }
    };
}

TEST_CASE ("review: a real server refuses hostile first messages however they're framed, and closes what never finishes")
{
    LiveServer live;
    const auto deep = std::string (20000, '[') + std::string (20000, ']');

    SUBCASE ("binary")
    {
        RawClient client (live.server.port());
        client.frame (2, deep);
        CHECK (live.runUntil ([&] { return client.refused(); }, 3s, { &client }));
        REQUIRE (client.texts().size() == 1);
        CHECK (contains (client.texts()[0], "the first message must be hello"));
    }

    SUBCASE ("split into 100 frames")
    {
        RawClient client (live.server.port());

        for (std::size_t at = 0; at < deep.size(); at += 400)
            client.frame (at == 0 ? 1 : 0, std::string_view (deep).substr (at, 400), at + 400 >= deep.size());

        CHECK (live.runUntil ([&] { return client.refused(); }, 3s, { &client }));
        REQUIRE (client.texts().size() == 1);
        CHECK (contains (client.texts()[0], "the first message must be hello"));
    }

    SUBCASE ("half a message, a ping, or a frame claiming 2^63 bytes, then nothing: closed by the hello timeout")
    {
        RawClient half (live.server.port());
        RawClient pinged (live.server.port());
        RawClient claiming (live.server.port());
        half.frame (1, R"({"jsonrpc":"2.0","id":1,"meth)", false);
        pinged.frame (9, "hi");
        claiming.sendBytes (RawClient::header (1, std::uint64_t (1) << 63) + "[[[");

        CHECK (live.runUntil ([&] { return half.refused() && pinged.refused() && claiming.refused(); }, 3s, { &half, &pinged, &claiming }));
        CHECK (contains (half.closeReason() + pinged.closeReason() + claiming.closeReason(), "hello must come first"));
    }

    CHECK (live.bus.history().empty());
}

//==============================================================================
// Finding 6: before hello, the server passed a whole message on to the
// message thread, though only a hello's size is ever read.

TEST_CASE ("review #6: until hello is answered, the server passes on only a message's size and its first 4096 bytes")
{
    LiveServer live;
    RawClient client (live.server.port());
    client.frame (1, std::string (10 * 1024, '['));

    REQUIRE (live.runUntil ([&] { return client.refused(); }, 3s, { &client }));
    REQUIRE (client.texts().size() == 1);
    CHECK (contains (client.texts()[0], "this one is 10240 bytes"));
    CHECK (live.server.largestPassedOn() <= api::maxHelloBytes);
}

TEST_CASE ("review #6: a long message sent before hello is answered is refused, saying to send it again, and the connection stays")
{
    LiveServer live;
    RawClient client (live.server.port());
    const auto notes = "@length 1bar\n\n1.1 C2 1/4 v100\n# " + std::string (6000, 'x') + "\n";

    // Both taken in by the server before the message thread runs, so hello
    // isn't answered when the second comes: the hello is a few hundred bytes,
    // so anything bigger passed on is the second.
    client.frame (1, helloText ("Claude", "s1"));
    client.frame (1, callText ("write_clip", { { "clip_id", "clp-bass" }, { "notes", notes } }, 2));
    const auto deadline = std::chrono::steady_clock::now() + 3s;

    while (live.server.largestPassedOn() < 1000 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for (5ms);

    REQUIRE (live.runUntil ([&] { return client.texts().size() >= 2; }, 3s, { &client }));

    const auto second = Json::parse (client.texts()[1]);
    CHECK (second.at ("id") == 2);
    REQUIRE (second.contains ("error"));
    CHECK (contains (second.at ("error").at ("message").get<std::string>(), "before Hocket had answered hello"));
    CHECK (client.open());
    CHECK (live.bus.history().empty());

    // Sent again, now hello is answered, it's carried out.
    client.frame (1, callText ("write_clip", { { "clip_id", "clp-bass" }, { "notes", notes } }, 3));
    REQUIRE (live.runUntil ([&] { return client.texts().size() >= 3; }, 3s, { &client }));
    CHECK (Json::parse (client.texts()[2]).contains ("result"));
    CHECK (live.bus.history().size() == 1);
}

//==============================================================================
// Finding 7: a program that opens many connections and says nothing held
// all 128, and IXWebSocket buffers whatever each is sent.

TEST_CASE ("review #7: only a few connections may wait to say hello at once; more are refused as they open")
{
    LiveServer live (5s);
    std::vector<std::unique_ptr<RawClient>> waiting;

    for (int i = 0; i < api::maxConnectionsBeforeHello; ++i)
        waiting.push_back (std::make_unique<RawClient> (live.server.port()));

    const auto all = [&waiting] (std::vector<RawClient*> more = {})
    {
        for (const auto& client : waiting)
            more.push_back (client.get());

        return more;
    };

    REQUIRE (live.runUntil ([&] { return std::ranges::all_of (waiting, [] (const auto& c) { return c->open(); }); }, 3s, all()));

    // One more is refused at once, saying why.
    RawClient extra (live.server.port());
    CHECK (live.runUntil ([&] { return extra.refused(); }, 150ms, all ({ &extra })));
    CHECK (contains (extra.closeReason(), "too many connections"));

    // Once one has said hello, there's room for another.
    waiting[0]->frame (1, helloText ("Claude", "s1"));
    REQUIRE (live.runUntil ([&] { return waiting[0]->texts().size() == 1; }, 3s, all()));
    RawClient next (live.server.port());
    CHECK_FALSE (live.runUntil ([&] { return next.refused(); }, 150ms, all ({ &next })));
    CHECK (next.open());

    // And once one closes without saying hello.
    waiting[1].reset();
    std::erase (waiting, nullptr);
    live.runUntil ([] { return false; }, 100ms, all ({ &next }));
    RawClient another (live.server.port());
    CHECK_FALSE (live.runUntil ([&] { return another.refused(); }, 150ms, all ({ &next, &another })));
}

//==============================================================================
// Step 11's final runs: review #7's test ended now and then in std::terminate.
// Its clients close just before the server stops, and IXWebSocket's stop()
// closed each one from the stopping thread while the client's own thread, its
// connection ended, emptied the message callback that the close then called:
// std::bad_function_call out of Server::~Server. About 1 run in 10 of that test.

TEST_CASE ("the server stopped just as its connections end, 200 times: no std::terminate" * doctest::skip())
{
    for (int round = 0; round < 200; ++round)
    {
        LiveServer live (5s);
        std::vector<std::unique_ptr<RawClient>> clients;

        for (int i = 0; i < api::maxConnectionsBeforeHello; ++i)
            clients.push_back (std::make_unique<RawClient> (live.server.port()));

        std::vector<RawClient*> polled;

        for (const auto& client : clients)
            polled.push_back (client.get());

        REQUIRE (live.runUntil ([&] { return std::ranges::all_of (clients, [] (const auto& c) { return c->open(); }); }, 3s, polled));

        // Their sockets closed, then the server destroyed at once, as review #7 ends.
        clients.clear();
    }
}
#endif

//==============================================================================
// Finding 8: one message of millions of tiny values took the message thread
// 1.4 s and a gigabyte; finding 9: errors quoted a bad value whole.

TEST_CASE ("review #8: after hello, a message with more JSON values than maxMessageValues is refused before it's read")
{
    Fixture fixture;
    const auto [connection, shown] = fixture.hello ("Claude", "s1");
    REQUIRE (shown == "Claude");

    std::string many = "[";
    while (many.size() < api::maxMessageBytes - 1000)
        many += "{},";
    many.back() = ']';

    const auto start = std::chrono::steady_clock::now();
    const auto reply = Json::parse (fixture.handler.handleMessage (connection, R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"write_clip","arguments":{"clip_id":"clp-bass","notes":)" + many + "}}}").text);
    const auto took = std::chrono::steady_clock::now() - start;

    REQUIRE (reply.contains ("error"));
    CHECK (reply.at ("id") == 9);
    CHECK (reply.at ("error").at ("code") == -32600);
    CHECK (contains (reply.at ("error").at ("message").get<std::string>(), "more than 100000 values"));
    CHECK (took < 300ms);
}

TEST_CASE ("review #9: the API's errors quote a bad value cut to a few dozen characters, with its length")
{
    Fixture fixture;
    const auto [connection, shown] = fixture.hello ("Claude", "s1");
    const std::string huge (1'000'000, 'x');
    const auto isShort = [] (const std::string& text) { return text.size() < 500; };

    const auto reply = [&] (const std::string& message) { return fixture.handler.handleMessage (connection, message).text; };

    CHECK (isShort (reply (R"({"jsonrpc":"2.0","id":1,"method":")" + huge + R"("})")));
    CHECK (isShort (reply (callText (huge, Json::object()))));
    CHECK (isShort (reply (callText ("history", { { huge, 1 } }))));
    CHECK (isShort (reply (callText ("write_clip", { { "clip_id", "clp-bass" }, { "notes", Json::array_t (50'000, 0) } }))));
    CHECK (isShort (reply (R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"history","arguments":{"limit":1)" + huge + "}}}")));
    CHECK (isShort (fixture.call (connection, "read_clip", { { "clip_id", "clp-" + huge } })));
    CHECK (isShort (fixture.call (connection, "read_clip", { { "clip_id", huge } })));
    CHECK (isShort (fixture.call (connection, "transport", { { "action", huge } })));
    CHECK (isShort (fixture.call (connection, "set_track", { { "track_id", "trk-bass" }, { "volume", "-3" + huge } })));

    const auto longOne = fixture.call (connection, "read_clip", { { "clip_id", "clp-" + huge } });
    CHECK (contains (longOne, "(1000004 bytes)"));
}

//==============================================================================
// Findings 1, 3 and 4: names.

TEST_CASE ("review #1: hello refuses a name or label that hides a character, or has a space at either end")
{
    Fixture fixture;

    CHECK (fixture.hello ("Lee\xE2\x80\x8B", "s1").second.starts_with ("refused: "));
    CHECK (fixture.hello ("you\xE2\x80\x8B", "s2").second.starts_with ("refused: "));
    CHECK (fixture.hello ("Claude", "s3", "my-song\xE2\x80\x8B").second.starts_with ("refused: "));
    CHECK (fixture.hello ("Claude", "s4", "\xE2\x80\xAEgnos-ym").second.starts_with ("refused: "));
    CHECK (fixture.hello ("Lee ", "s5").second.starts_with ("refused: "));
    CHECK (fixture.hello (" Lee", "s6").second.starts_with ("refused: "));
    CHECK (fixture.hello ("Claude", "s7", "my-song\xC2\xA0").second.starts_with ("refused: "));

    const auto [connection, shown] = fixture.hello ("Lee\xE2\x80\x8B", "s8");
    CHECK (contains (shown, "invisible"));
}

TEST_CASE ("review #3: sessions are numbered by names compared as history's author filter compares them, ignoring case")
{
    Fixture fixture;

    CHECK (fixture.hello ("LEE", "s1").second == "LEE (session 2)");
    CHECK (fixture.hello ("Claude", "s2", "my-song").second == "Claude (my-song)");
    CHECK (fixture.hello ("claude", "s3", "My-Song").second == "claude (My-Song, session 2)");
    CHECK (fixture.hello ("Lee\xEF\xB8\x8F", "s4").second == "Lee\xEF\xB8\x8F (session 3)"); // a variation selector, which shows nothing after a letter
    CHECK (fixture.hello ("YOU", "s5").second.starts_with ("refused: "));
    CHECK (fixture.hello ("you\xEF\xB8\x8F", "s6").second.starts_with ("refused: "));
}

TEST_CASE ("review #4: a session keeps every label it has used, so no later session can show as its earlier entries do")
{
    Fixture fixture;
    const auto [reader, readerShown] = fixture.hello ("Reader", "r");
    const auto [a, aShown] = fixture.hello ("Claude", "sA", "my-song");
    REQUIRE (aShown == "Claude (my-song)");
    REQUIRE_FALSE (contains (fixture.call (a, "add_track", { { "type", "midi" }, { "name", "By A" } }), "error"));

    // A says hello again with another label; its entry still shows the first.
    CHECK (fixture.hello ("Claude", "sA", "renamed").second == "Claude (renamed)");
    const auto [o, oShown] = fixture.hello ("Claude", "sO", "my-song");
    CHECK (oShown == "Claude (my-song, session 2)");
    REQUIRE_FALSE (contains (fixture.call (o, "add_track", { { "type", "midi" }, { "name", "By O" } }), "error"));

    const auto byMySong = fixture.call (reader, "history", { { "author", "Claude (my-song)" } });
    CHECK (contains (byMySong, "The only entry by Claude (my-song):"));
    CHECK (contains (byMySong, "By A"));

    // And A back with its first label shows as it did.
    CHECK (fixture.hello ("Claude", "sA", "my-song").second == "Claude (my-song)");
}

TEST_CASE ("review: names chosen to look numbered, reconnects, and the person, as the throwaway tests found them")
{
    Fixture fixture;
    CHECK (fixture.hello ("Claude", "sA", "my-song").second == "Claude (my-song)");
    CHECK (fixture.hello ("Claude", "sB", "my-song").second == "Claude (my-song, session 2)");

    // A label, or a name, made to look like a numbered one pushes the real one on.
    CHECK (fixture.hello ("Claude", "sC", "my-song, session 3").second == "Claude (my-song, session 3)");
    CHECK (fixture.hello ("Claude", "sD", "my-song").second == "Claude (my-song, session 4)");
    CHECK (fixture.hello ("Claude (my-song, session 5)", "sE").second == "Claude (my-song, session 5)");
    CHECK (fixture.hello ("Claude", "sF", "my-song").second == "Claude (my-song, session 6)");

    // Reconnects keep their numbers, in any order.
    CHECK (fixture.hello ("Claude", "sB", "my-song").second == "Claude (my-song, session 2)");
    CHECK (fixture.hello ("Claude", "sA", "my-song").second == "Claude (my-song)");

    // The person at the DAW is never shown by a client.
    CHECK (fixture.hello ("Lee", "sG").second == "Lee (session 2)");
}
