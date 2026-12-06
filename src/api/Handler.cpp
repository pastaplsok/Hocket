#include "api/Handler.h"
#include "core/Quoting.h"
#include "api/Tools.h"
#include "core/project/Rules.h"
#include "core/project/StrictJson.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cassert>
#include <set>

namespace hocket::api
{
namespace
{
    using Json = nlohmann::json;

    // JSON-RPC 2.0 error codes; -32001 and -32002 are in the range left for servers.
    constexpr int parseError = -32700;
    constexpr int invalidRequest = -32600;
    constexpr int methodNotFound = -32601;
    constexpr int invalidParams = -32602;
    constexpr int internalErrorCode = -32603;
    constexpr int notAuthenticated = -32001;
    constexpr int differentBuild = -32002;

    constexpr std::size_t maxNameLength = 64;
    constexpr std::size_t maxSessionLength = 128;

    std::string singleQuoted (std::string_view text)
    {
        return "'" + std::string (text) + "'";
    }

    std::string jsonQuoted (std::string_view text)
    {
        return "\"" + std::string (text) + "\"";
    }

    std::string dump (const Json& json)
    {
        // Clip text read from disk isn't checked for valid UTF-8, so don't throw on it.
        return json.dump (-1, ' ', false, Json::error_handler_t::replace);
    }

    std::string resultReply (const Json& id, Json result)
    {
        return dump ({ { "jsonrpc", "2.0" }, { "id", id }, { "result", std::move (result) } });
    }

    std::string errorReply (const Json& id, int code, const std::string& message)
    {
        return dump ({ { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", message } } } });
    }

    std::string firstLine (std::string_view text)
    {
        return std::string (text.substr (0, text.find ('\n')));
    }

    // Values are read by reference, never copied: nlohmann copies by recursion.
    const Json& emptyObject()
    {
        static const Json empty = Json::object();
        return empty;
    }

    // "16 MiB (16777216 bytes)"
    std::string bytesText (std::size_t bytes)
    {
        return bytes % (1024 * 1024) == 0 ? std::to_string (bytes / (1024 * 1024)) + " MiB (" + std::to_string (bytes) + " bytes)"
                                          : std::to_string (bytes) + " bytes";
    }

    std::string tooBigText (std::size_t bytes)
    {
        return "the message is " + std::to_string (bytes) + " bytes, but Hocket takes at most " + bytesText (maxMessageBytes)
             + " in one, so nothing was carried out; a write_clip of 999 bars with four notes on every sixteenth is under 2 MB";
    }

    std::string helloTooBigText (std::size_t bytes)
    {
        return "the first message must be hello, which is at most " + std::to_string (maxHelloBytes) + " bytes; this one is " + std::to_string (bytes)
             + " bytes, so it wasn't read";
    }

    // Compares every byte, so the time it takes doesn't tell how much of a guess was right.
    bool sameToken (std::string_view a, std::string_view b)
    {
        if (a.size() != b.size())
            return false;

        unsigned char difference = 0;

        for (std::size_t i = 0; i < a.size(); ++i)
            difference |= static_cast<unsigned char> (a[i] ^ b[i]);

        return difference == 0;
    }

    // Names end up in messages, the history and the log, which list one
    // entry per line: one line of text, as a track's name is (SPEC §4.4),
    // and nothing hidden in it, so no client can pass for another, or for
    // the person, by a character no one sees (SPEC §3.1).
    bool isPlainText (std::string_view text, std::size_t maxLength)
    {
        return project::isAuthorNameText (text, maxLength);
    }

    constexpr std::string_view nameRule = "with no space at either end, and no control character or invisible one, like a zero-width space "
                                          "or a direction mark";

    struct HelloError
    {
        int code = 0;
        std::string message;
    };

    std::string stringParam (const Json& params, const char* key)
    {
        return params.contains (key) && params.at (key).is_string() ? params.at (key).get<std::string>() : std::string();
    }

    // A client from another build may list tools this one doesn't have, or
    // describe them differently (Protocol.h), so it's turned away.
    std::optional<HelloError> checkBuild (const Json& params, std::string_view fingerprint)
    {
        const auto version = stringParam (params, "version");
        const auto theirs = stringParam (params, "fingerprint");
        const auto ours = std::string (hocketVersion());

        if (version == ours && theirs == fingerprint)
            return {};

        std::string what;

        if (! isPlainText (version, maxNameLength) || theirs.empty())
            what = "hocket-mcp and this Hocket (" + ours + ") come from different builds: hocket-mcp's hello has no version or fingerprint.";
        else if (version != ours)
            what = "hocket-mcp " + version + " and this Hocket (" + ours + ") come from different builds.";
        else
            what = "hocket-mcp and this Hocket come from different builds of version " + ours + ": their tools or protocol differ.";

        return HelloError { differentBuild, what + " Rebuild hocket-mcp from the same source as Hocket and reinstall it, "
                                                   "then restart the MCP client so it starts the new hocket-mcp." };
    }

    // Reads the client's identity from hello's params into author.
    std::optional<HelloError> readHello (const Json& params, std::string_view token, std::string_view fingerprint, commands::Author& author)
    {
        static const std::set<std::string> keys { "token", "version", "fingerprint", "client", "session", "label" };
        const auto format = std::string (R"(hello's params are {"token": "...", "version": "...", "fingerprint": "...", )"
                                         R"("client": "Claude", "session": "...", "label": "..."}, with label optional)");

        if (! params.is_object())
            return HelloError { invalidParams, format };

        if (! params.contains ("token") || ! params.at ("token").is_string())
            return HelloError { invalidParams, "hello needs \"token\": the token from Hocket's token file" };

        if (! sameToken (params.at ("token").get<std::string>(), token))
            return HelloError { notAuthenticated, "the token is wrong. Hocket makes a new one each time it starts, so read the current one from its token file" };

        // Before the other checks: another build's hello may have other params.
        if (auto error = checkBuild (params, fingerprint))
            return error;

        for (const auto& [key, value] : params.items())
            if (! keys.contains (key))
                return HelloError { invalidParams, "hello has no parameter " + quotedInput (key) + "; " + format };

        author = { stringParam (params, "client"), stringParam (params, "session"), stringParam (params, "label") };

        if (! isPlainText (author.name, maxNameLength))
            return HelloError { invalidParams, "hello needs \"client\": the client's name as people should see it in the history, e.g. \"Claude\" "
                                               "(one line of text, 1 to 64 bytes, " + std::string (nameRule) + ")" };

        // History's words for the reader and for everyone else (SPEC §3.1).
        if (commands::isReservedName (author.name))
            return HelloError { invalidParams, "hello's \"client\" can't be " + jsonQuoted (author.name)
                                                   + ": history calls the reader \"you\" and everyone else \"others\", so no client may be named either. "
                                                     "Use the client's own name, e.g. \"Claude\"" };

        if (! project::isOneLineText (author.session, maxSessionLength))
            return HelloError { invalidParams, "hello needs \"session\": an ID that stays the same for the client's whole session, "
                                               "across reconnects (one line of text, 1 to 128 bytes: no control characters or line breaks)" };

        if (params.contains ("label") && ! (params.at ("label").is_string() && (author.label.empty() || isPlainText (author.label, maxNameLength))))
            return HelloError { invalidParams, "hello's \"label\" is optional, and tells two clients with the same name apart, e.g. \"drums\" "
                                               "(one line of text, up to 64 bytes, " + std::string (nameRule) + ")" };

        return {};
    }

    std::string toolNames (std::chrono::seconds idleTimeout)
    {
        std::string names;

        for (const auto& tool : toolDefinitions (idleTimeout))
            names += (names.empty() ? "" : ", ") + tool.at ("name").get<std::string>();

        return names;
    }
}

//==============================================================================
Handler::Handler (commands::CommandBus& commandBus, HandlerOptions handlerOptions)
    : bus (commandBus), options (std::move (handlerOptions))
{
    assert (! options.token.empty());
}

void Handler::connectionOpened (int connectionId)
{
    connections.emplace (connectionId, std::nullopt);
}

Reply Handler::handleMessage (int connectionId, std::string_view message)
{
    // It runs on the message thread, where an exception would end Hocket, music and all.
    try
    {
        return handleRequest (connectionId, message);
    }
    catch (const std::exception& error)
    {
        return internalError (connectionId, message, error.what());
    }
    catch (...)
    {
        return internalError (connectionId, message, "an exception that isn't a std::exception");
    }
}

Reply Handler::handleOversized (int connectionId, std::size_t bytes, std::string_view start)
{
    const auto connection = connections.find (connectionId);

    if (connection == connections.end())
        return {};

    if (! connection->second)
    {
        log ("refused a connection: " + helloTooBigText (bytes));
        return { errorReply (requestIdIn (start.substr (0, maxHelloBytes)), invalidRequest, helloTooBigText (bytes)), true };
    }

    // Sent before hello's answer came, when only a hello's size is taken (SPEC §6.3).
    if (bytes <= maxMessageBytes)
        return { errorReply (requestIdIn (start), invalidRequest,
                             "this message came before Hocket had answered hello, and until then nothing longer than a hello ("
                                 + std::to_string (maxHelloBytes) + " bytes) is read, so it wasn't read or carried out; hello is answered now, so send it again") };

    return { errorReply (requestIdIn (start), invalidRequest, tooBigText (bytes)) };
}

bool Handler::saidHello (int connectionId) const
{
    const auto connection = connections.find (connectionId);
    return connection != connections.end() && connection->second.has_value();
}

Reply Handler::internalError (int connectionId, std::string_view, const std::string& what)
{
    // The request's ID, if it got as far as reading one.
    const auto id = handlingId;

    // Before hello, the connection's state is unclear, so it's closed and the client starts again.
    const auto connection = connections.find (connectionId);
    const auto helloDone = connection != connections.end() && connection->second.has_value();

    try
    {
        log ("internal error: " + what);
    }
    catch (...)
    {
    }

    // What to look at depends on the tool (SPEC §6.3): one that only reads changed nothing.
    const auto check = handlingTool.empty() ? std::string ("check with history before trying again") : howToCheck (handlingTool);
    const auto text = check.empty() ? "Hocket hit an internal error while handling this request (" + what + "). " + handlingTool
                                          + " only reads, so nothing changed: try again"
                                    : "Hocket hit an internal error while handling this request (" + what
                                          + "), so it may or may not have been carried out; " + check;

    return { errorReply (id, internalErrorCode, text), ! helloDone };
}

Reply Handler::handleRequest (int connectionId, std::string_view message)
{
    const auto connection = connections.find (connectionId);
    assert (connection != connections.end());

    if (connection == connections.end())
        return {};

    const auto helloDone = connection->second.has_value();
    handlingId = nullptr;
    handlingTool.clear();

    // Before hello, any mistake closes the connection.
    const auto fail = [this, helloDone] (const Json& id, int code, const std::string& text)
    {
        if (! helloDone)
            log ("refused a connection: " + text);

        return Reply { errorReply (id, code, text), ! helloDone };
    };

    // Before hello, only something the size of a hello is read at all (SPEC §6.3).
    if (! helloDone && message.size() > maxHelloBytes)
        return fail (requestIdIn (message.substr (0, maxHelloBytes)), invalidRequest, helloTooBigText (message.size()));

    if (message.size() > maxMessageBytes)
        return fail (requestIdIn (message), invalidRequest, tooBigText (message.size()));

    // With Hocket's limits (SPEC §4.1, §6.3), so nothing read can be too deep
    // to copy, nor so many values that reading takes the message thread long.
    auto read = project::readJson (message, maxMessageValues);

    if (! read.value)
    {
        const auto code = read.problem == project::JsonRead::Problem::syntax           ? parseError
                        : read.problem == project::JsonRead::Problem::numberOutOfRange ? invalidParams
                                                                                         : invalidRequest;
        const auto where = read.problem == project::JsonRead::Problem::syntax ? std::string() : " (at byte " + std::to_string (read.offset) + ")";

        return fail (requestIdIn (message), code, "the message " + read.detail + where + (helloDone ? ", so nothing was carried out" : ""));
    }

    const Json& request = *read.value;

    if (request.is_array())
        return fail (nullptr, invalidRequest, "batches aren't supported; send one request per message");

    if (! request.is_object() || ! request.contains ("jsonrpc") || request.at ("jsonrpc") != "2.0")
        return fail (nullptr, invalidRequest, R"(a request is a JSON-RPC 2.0 object: {"jsonrpc": "2.0", "id": 1, "method": "...", "params": {...}})");

    const auto hasId = request.contains ("id");
    const auto id = hasId ? request.at ("id") : Json();

    if (! (id.is_string() || id.is_number_integer() || id.is_null()))
        return fail (nullptr, invalidRequest, "a request's \"id\" must be a string or a whole number");

    handlingId = id;

    if (! request.contains ("method") || ! request.at ("method").is_string())
        return fail (id, invalidRequest, "a request needs \"method\": hello, tools/list or tools/call");

    const auto method = request.at ("method").get<std::string>();
    const Json& params = request.contains ("params") ? request.at ("params") : emptyObject();

    // The tool it calls, as soon as it's known, for what to check after an internal error.
    if (method == "tools/call" && params.is_object() && params.contains ("name") && params.at ("name").is_string())
        handlingTool = params.at ("name").get<std::string>();

    if (! helloDone)
    {
        if (method != "hello")
            return fail (id, notAuthenticated, "send hello with the token first; nothing else is accepted before it");

        commands::Author author;

        if (const auto error = readHello (params, options.token, fingerprint, author))
            return fail (id, error->code, error->message);

        if (! hasId)
        {
            log ("refused a connection: its hello had no id, so it couldn't be answered");
            return { {}, true };
        }

        // Shown apart from every other session, and from the person at the DAW (SPEC §3.1).
        author.number = numberFor (author);
        auto* client = findClient (author);

        if (client == nullptr)
            client = &clients.emplace_back (Client { author });

        client->author.label = author.label;
        client->author.number = author.number;
        client->lastRequest = options.now();
        ++client->connections;
        connection->second = author;

        log (commands::displayName (author) + " connected (session " + author.session + ")");
        return { resultReply (id, { { "server", options.serverName }, { "version", hocketVersion() }, { "author", commands::displayName (author) } }) };
    }

    // A request of any kind restarts the idle clock (SPEC §3.1), notifications included.
    const auto& author = *connection->second;
    auto* client = findClient (author);
    assert (client != nullptr);
    client->lastRequest = options.now();

    // Notifications get no reply, and the API has none of its own.
    if (! hasId)
        return {};

    if (method == "hello")
        return fail (id, invalidRequest, "this connection has already said hello");

    if (method == "tools/list")
        return { resultReply (id, { { "tools", toolDefinitions (options.idleTimeout) } }) };

    if (method != "tools/call")
        return fail (id, methodNotFound, "there's no method " + quotedInput (method) + "; the methods are hello, tools/list and tools/call");

    if (! params.is_object() || ! params.contains ("name") || ! params.at ("name").is_string())
        return fail (id, invalidParams, R"(tools/call's params are {"name": "<tool>", "arguments": {...}})");

    const auto name = params.at ("name").get<std::string>();
    const Json& arguments = params.contains ("arguments") && ! params.at ("arguments").is_null() ? params.at ("arguments") : emptyObject();
    auto result = callTool (bus, author, name, arguments);

    if (! result)
        return fail (id, invalidParams, "there's no tool " + quotedInput (name) + "; the tools are " + toolNames (options.idleTimeout));

    // Tell the client what happened to its transaction while it wasn't looking.
    for (const auto& note : client->notes)
        result->content.push_back ("Note: " + note);

    client->notes.clear();

    if (! isReadOnlyTool (name) || result->isError)
        log (commands::displayName (author) + ": " + name + (result->isError ? " failed: " : ": ") + firstLine (result->content.front()));

    auto content = Json::array();

    for (const auto& text : result->content)
        content.push_back ({ { "type", "text" }, { "text", text } });

    return { resultReply (id, { { "content", std::move (content) }, { "isError", result->isError } }) };
}

void Handler::connectionClosed (int connectionId)
{
    const auto connection = connections.find (connectionId);

    if (connection == connections.end())
        return;

    const auto author = connection->second;
    connections.erase (connection);

    if (! author)
        return;

    auto* client = findClient (*author);
    assert (client != nullptr);
    --client->connections;
    log (commands::displayName (*author) + " disconnected");

    // A client may have several connections; only the last one leaving ends its transaction.
    if (client->connections == 0)
        interrupt (*client, "when you disconnected", "disconnected");

    forgetIfDone (*author);
}

void Handler::checkIdle()
{
    const auto open = bus.openTransaction();

    if (! open)
        return;

    auto* client = findClient (open->author);

    if (client == nullptr || options.now() - client->lastRequest < options.idleTimeout)
        return;

    const auto timeout = durationText (options.idleTimeout);
    interrupt (*client, "after " + timeout + " with no request from you", "no request for " + timeout);
}

void Handler::interrupt (Client& client, const std::string& when, const std::string& reason)
{
    if (const auto open = bus.openTransaction(); ! open || open->author != client.author)
        return;

    const auto result = bus.interruptTransaction (client.author);
    assert (result.ok);

    // e.g. "after 10 minutes with no request from you, your transaction "wrote bridge" was closed; its edits are #3 ..."
    client.notes.push_back (when + ", your " + result.message);
    log (commands::displayName (client.author) + ": " + result.message + " (" + reason + ")");
}

int Handler::numberFor (const commands::Author& author)
{
    const auto same = [&author] (const Named& named) { return named.name == author.name && named.session == author.session; };

    if (const auto earlier = std::ranges::find_if (named, [&same, &author] (const Named& other) { return same (other) && other.label == author.label; });
        earlier != named.end())
        return earlier->number;

    // Whether another session, or the person, shows as the author would with this number.
    const auto taken = [this, &author, &same] (int number)
    {
        const auto shown = commands::nameKey (commands::displayName ({ author.name, author.session, author.label, number }));

        return shown == commands::nameKey (options.localUser)
            || std::ranges::any_of (named, [&same, &shown] (const Named& other)
                                    { return ! same (other) && commands::nameKey (commands::displayName ({ other.name, other.session, other.label, other.number })) == shown; });
    };

    auto number = 0;

    while (taken (number))
        number = number == 0 ? 2 : number + 1;

    named.push_back ({ author.name, author.session, author.label, number });
    return number;
}

Handler::Client* Handler::findClient (const commands::Author& author)
{
    const auto client = std::ranges::find (clients, author, &Client::author);
    return client == clients.end() ? nullptr : &*client;
}

void Handler::forgetIfDone (const commands::Author& author)
{
    std::erase_if (clients, [&author] (const Client& client) { return client.author == author && client.connections == 0 && client.notes.empty(); });
}

void Handler::log (const std::string& message) const
{
    if (options.log)
        options.log (message);
}
}
