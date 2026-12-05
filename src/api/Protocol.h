#pragma once

// What both ends of the WebSocket API must agree on (SPEC §6.3). The DAW and
// hocket-mcp compile in the same tool definitions (Tools.h), and hocket-mcp
// serves them itself, so a client sees the tools before Hocket is running.
// hello carries the client's version and build fingerprint, and the DAW
// refuses a client from another build, so the tools a client was shown are
// the ones the DAW runs.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>

namespace hocket::api
{
    // Bump it when hello, the messages or their formats change in a way the
    // tool definitions don't show.
    constexpr int protocolVersion = 2; // 2: hello's names follow the naming rules, and messages have limits (bug sweep area 4)

    // How long a transaction stays open without a request from its owner
    // (SPEC §3.1). begin_transaction's description gives it, so the DAW and
    // hocket-mcp must use the same value.
    constexpr std::chrono::seconds defaultIdleTimeout = std::chrono::minutes (10);

    // A connection's first message must be hello, at most this long (SPEC
    // §6.3): a real one is about 300 bytes. Anything else first, or longer,
    // is refused without being read further, and the connection closed.
    constexpr std::size_t maxHelloBytes = 4096;

    // A connection that sends nothing in this long after it opens is closed,
    // so idle connections can't use up the server's (SPEC §6.3).
    constexpr std::chrono::seconds helloTimeout { 5 };

    // The longest message the API takes after hello, and hocket-mcp from its
    // client (SPEC §6.3). The largest write_clip a song could need, 999 bars
    // of 4/4 with four notes on every sixteenth, each line its own, is about
    // 1.7 MB as a message; 999 bars of 32/2 (the longest bar there is) with a
    // note on every sixteenth is about 6.9 MB.
    constexpr std::size_t maxMessageBytes = 16 * 1024 * 1024;

    // The most JSON values one message may hold, counting every object,
    // array, string, number, true, false and null, but not object keys (SPEC
    // §6.3). A tool call holds a few dozen; a patch_clip of a thousand edits,
    // about 3,000. Within the 16 MiB, a message of millions of tiny values
    // would take a second and a gigabyte to read, so it's refused unread.
    constexpr std::size_t maxMessageValues = 100'000;

    // How many connections may be open at once without having had hello
    // answered (SPEC §6.3). Clients say hello as they connect, so a few is
    // plenty; more are refused as they open, so a program that opens many
    // and says nothing can't hold the server's connections, nor the memory
    // IXWebSocket buffers for each.
    constexpr int maxConnectionsBeforeHello = 4;

    // Hocket's version, e.g. "0.0.1". It stays the same through development,
    // so the fingerprint is what tells two builds apart.
    std::string_view hocketVersion();

    // A hash of protocolVersion and the tool definitions (with the default idle
    // timeout), as 16 hex digits. Builds with the same fingerprint speak the same API.
    std::string buildFingerprint();

    // A client's session ID for hello (SPEC §3.1): 16 bytes from the OS's secure
    // random source, as 32 hex digits; empty if the OS can't supply them. Make
    // one when the client starts and send it on every connection.
    std::string makeSessionId();

    // The ID of a JSON-RPC request that can't be read whole (too long, too
    // deep, or not JSON after its ID), for its error reply: found by skimming
    // the outermost object's members, without parsing them; null if it has none.
    nlohmann::json requestIdIn (std::string_view message);
}
