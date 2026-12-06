#include "mcp/Bridge.h"
#include "core/Quoting.h"

#include "api/TokenFile.h"
#include "api/Tools.h"
#include "core/Paths.h"
#include "core/commands/Commands.h"
#include "core/project/Rules.h"
#include "core/project/StrictJson.h"

#include <algorithm>
#include <array>
#include <cassert>

namespace hocket::mcp
{
namespace
{
    using Json = nlohmann::json;

    // JSON-RPC 2.0 error codes.
    constexpr int parseError = -32700;
    constexpr int invalidRequest = -32600;
    constexpr int methodNotFound = -32601;
    constexpr int invalidParams = -32602;
    constexpr int internalErrorCode = -32603;

    constexpr std::size_t maxNameLength = 64; // hello's limit for names and labels

    // Newest first. A client asking for one of these gets it; any other gets the newest.
    constexpr std::array<std::string_view, 4> protocolVersions { "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05" };

    const std::string notRunning = "Hocket isn't running: start it with `hocket-headless --play <project folder>`, then try again.";

    std::string singleQuoted (std::string_view text)
    {
        return "'" + std::string (text) + "'";
    }

    std::string dump (const Json& json)
    {
        // Tool results carry clip text read from disk, which isn't checked for valid UTF-8.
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

    // A tool result the model reads as a failure (MCP's isError).
    Json toolError (const std::string& text)
    {
        return { { "content", { { { "type", "text" }, { "text", text } } } }, { "isError", true } };
    }

    std::string seconds (std::chrono::milliseconds duration)
    {
        return api::durationText (std::chrono::ceil<std::chrono::seconds> (duration));
    }

    // Values are read by reference, never copied: nlohmann copies by recursion.
    const Json& emptyObject()
    {
        static const Json empty = Json::object();
        return empty;
    }

    // "16 MiB (16777216 bytes)"
    std::string capText()
    {
        return std::to_string (api::maxMessageBytes / (1024 * 1024)) + " MiB (" + std::to_string (api::maxMessageBytes) + " bytes)";
    }

    std::string errorMessage (const Json& response)
    {
        const auto& error = response.at ("error");
        return error.is_object() && error.contains ("message") && error.at ("message").is_string() ? error.at ("message").get<std::string>()
                                                                                                    : dump (error);
    }
}

//==============================================================================
Bridge::Bridge (BridgeOptions bridgeOptions)
    : options (std::move (bridgeOptions)),
      tools (api::toolDefinitions (api::defaultIdleTimeout))
{
    assert (! options.session.empty());
}

std::string Bridge::handleMessage (std::string_view message)
{
    // Anything thrown is answered, and the bridge goes on: if it ended, the
    // client would lose Hocket's tools, and a new bridge is a new author.
    try
    {
        return handleRequest (message);
    }
    catch (const std::exception& error)
    {
        return internalError (message, error.what());
    }
    catch (...)
    {
        return internalError (message, "an exception that isn't a std::exception");
    }
}

std::string Bridge::handleOversized (std::string_view start)
{
    log ("refused a message over " + capText());
    return errorReply (api::requestIdIn (start), invalidRequest,
                       "the message is longer than the " + capText() + " hocket-mcp takes in one, so it wasn't read or sent to Hocket");
}

std::string Bridge::internalError (std::string_view message, const std::string& what)
{
    try
    {
        log ("internal error: " + what);
        return errorReply (api::requestIdIn (message), internalErrorCode,
                           "hocket-mcp hit an internal error while handling this message (" + what + "), and carries on. If it was a tool "
                           "call, it may or may not have reached Hocket, so check before trying again");
    }
    catch (...)
    {
        return R"({"jsonrpc": "2.0", "id": null, "error": {"code": -32603, "message": "hocket-mcp hit an internal error"}})";
    }
}

std::string Bridge::handleRequest (std::string_view message)
{
    if (message.size() > api::maxMessageBytes)
        return errorReply (api::requestIdIn (message), invalidRequest,
                           "the message is " + std::to_string (message.size()) + " bytes, but hocket-mcp takes at most " + capText()
                               + " in one, so nothing was sent to Hocket");

    // With Hocket's limits (SPEC §4.1, §6.3), so nothing read can be too deep
    // to copy, nor so many values that reading takes long.
    auto read = project::readJson (message, api::maxMessageValues);

    if (! read.value)
    {
        const auto code = read.problem == project::JsonRead::Problem::syntax           ? parseError
                        : read.problem == project::JsonRead::Problem::numberOutOfRange ? invalidParams
                                                                                         : invalidRequest;
        const auto where = read.problem == project::JsonRead::Problem::syntax ? std::string() : " (at byte " + std::to_string (read.offset) + ")";
        return errorReply (api::requestIdIn (message), code,
                           "the message " + read.detail + where + (read.problem == project::JsonRead::Problem::syntax ? "" : ", so nothing was sent to Hocket"));
    }

    const Json& request = *read.value;

    if (request.is_array())
        return errorReply (nullptr, invalidRequest, "batches aren't supported; send one request per message");

    if (! request.is_object() || ! request.contains ("jsonrpc") || request.at ("jsonrpc") != "2.0")
        return errorReply (nullptr, invalidRequest, R"(a request is a JSON-RPC 2.0 object: {"jsonrpc": "2.0", "id": 1, "method": "...", "params": {...}})");

    // A response to a request of ours (there are none), or a notification:
    // notifications/initialized and notifications/cancelled need nothing.
    if (! request.contains ("method") || ! request.contains ("id"))
        return {};

    const auto& id = request.at ("id");

    if (! (id.is_string() || id.is_number_integer()))
        return errorReply (nullptr, invalidRequest, "a request's \"id\" must be a string or a whole number");

    if (! request.at ("method").is_string())
        return errorReply (id, invalidRequest, "a request's \"method\" must be a string");

    const auto method = request.at ("method").get<std::string>();
    const Json& params = request.contains ("params") ? request.at ("params") : emptyObject();

    if (method == "initialize")
        return resultReply (id, initialize (params));

    if (method == "ping")
        return resultReply (id, Json::object());

    if (method == "tools/list")
        return resultReply (id, { { "tools", tools } });

    if (method == "tools/call")
        return callTool (id, params);

    return errorReply (id, methodNotFound, "hocket-mcp has no method " + quotedInput (method) + "; it serves initialize, ping, tools/list and tools/call");
}

Json Bridge::initialize (const Json& params)
{
    auto requested = std::string();
    auto clientVersion = std::string();

    if (params.is_object())
    {
        if (params.contains ("protocolVersion") && params.at ("protocolVersion").is_string())
            requested = params.at ("protocolVersion").get<std::string>();

        if (params.contains ("clientInfo") && params.at ("clientInfo").is_object())
        {
            const auto& info = params.at ("clientInfo");

            if (info.contains ("name") && info.at ("name").is_string())
                clientName = info.at ("name").get<std::string>();

            if (info.contains ("version") && info.at ("version").is_string())
                clientVersion = info.at ("version").get<std::string>();
        }
    }

    const auto known = std::ranges::find (protocolVersions, requested) != protocolVersions.end();
    const auto version = known ? requested : std::string (protocolVersions.front());

    log ("client " + quotedInput (clientName) + " " + excerpt (clientVersion) + ", MCP " + excerpt (requested)
         + (known ? "" : " (unknown; offered " + version + ")"));

    return {
        { "protocolVersion", version },
        { "capabilities", { { "tools", { { "listChanged", false } } } } },
        { "serverInfo", { { "name", "hocket-mcp" }, { "title", "Hocket" }, { "version", options.version } } },
        { "instructions", "Hocket is a DAW (music production app) that you and the user work in together. These tools work on the "
                          "project open in the running Hocket; start with get_project_overview. Every change goes into one history "
                          "that the user shares, tagged with who made it." },
    };
}

std::string Bridge::callTool (const Json& id, const Json& params)
{
    if (! params.is_object() || ! params.contains ("name") || ! params.at ("name").is_string())
        return errorReply (id, invalidParams, R"(tools/call's params are {"name": "<tool>", "arguments": {...}})");

    const auto name = params.at ("name").get<std::string>();

    // Checked here too, so a misspelled tool isn't reported as Hocket not running.
    if (std::ranges::none_of (tools, [&name] (const Json& tool) { return tool.at ("name") == name; }))
    {
        std::string names;

        for (const auto& tool : tools)
            names += (names.empty() ? "" : ", ") + tool.at ("name").get<std::string>();

        return errorReply (id, invalidParams, "there's no tool " + quotedInput (name) + "; the tools are " + names);
    }

    if (const auto error = connect(); ! error.empty())
        return resultReply (id, toolError (error));

    // After a restart, a change may rest on a project the model no longer
    // has, so the first one is refused, saying why (SPEC §6.3); a read goes
    // through, with the note.
    if (restarted && ! api::isReadOnlyCall (name, params.contains ("arguments") ? params.at ("arguments") : emptyObject()))
    {
        restarted = false;
        log ("refused " + name + ", the first change after Hocket restarted");
        return resultReply (id, toolError ("Hocket has restarted since your last call, so the history has started over and the project may have "
                                           "changed (edits made before the restart may be gone). Nothing was changed: this call wasn't sent, "
                                           "since it may rest on what you saw before. Read get_project_overview, then send it again if it "
                                           "still makes sense."));
    }

    Json call { { "name", name } };

    if (params.contains ("arguments"))
        call["arguments"] = params.at ("arguments");

    const auto response = api.request ("tools/call", call, options.replyTimeout);
    // What to look at depends on the tool (SPEC §6.3).
    const auto check = api::howToCheck (name);
    const auto changes = check.empty() ? std::string() : " It may or may not have carried out the call, so " + check + ".";

    if (response.status == api::Client::Status::closed)
    {
        log ("the connection closed during " + name);
        return resultReply (id, toolError ("Hocket closed the connection before answering; it may have stopped or restarted." + changes));
    }

    if (response.status == api::Client::Status::timedOut)
    {
        // Its answer may yet come, and the next result says what it said.
        unanswered[response.id] = name;
        log (name + " got no answer within " + seconds (options.replyTimeout));
        return resultReply (id, toolError ("Hocket didn't answer within " + seconds (options.replyTimeout) + "." + changes));
    }

    if (response.message.contains ("error"))
    {
        const auto& error = response.message.at ("error");
        const auto code = error.is_object() && error.contains ("code") && error.at ("code").is_number_integer() ? error.at ("code").get<int>() : invalidRequest;
        return errorReply (id, code, errorMessage (response.message));
    }

    auto result = response.message.contains ("result") ? response.message.at ("result") : Json::object();

    // What answers to earlier calls that came too late said (SPEC §6.3).
    if (result.is_object() && result.contains ("content") && result.at ("content").is_array())
        for (auto& note : lateNotes())
            result["content"].push_back ({ { "type", "text" }, { "text", std::move (note) } });

    // Tell the model, once, that what it knew about the project may be out of date.
    if (restarted && result.is_object() && result.contains ("content") && result.at ("content").is_array())
    {
        result["content"].push_back ({ { "type", "text" },
                                       { "text", "Note: Hocket has restarted since your last call, so the history has started over and the "
                                                 "project may have changed (edits made before the restart may be gone). Call "
                                                 "get_project_overview before relying on what you saw earlier." } });
        restarted = false;
    }

    return resultReply (id, std::move (result));
}

std::vector<std::string> Bridge::lateNotes()
{
    std::vector<std::string> notes;

    for (const auto& late : api.takeLateResponses())
    {
        const auto id = late.at ("id").get<std::int64_t>();
        const auto call = unanswered.find (id);

        if (call == unanswered.end())
            continue;

        const auto tool = call->second;
        unanswered.erase (call);

        // A change, carried out or not, is worth saying; what a read said is stale now.
        const auto changes = ! api::isReadOnlyTool (tool);
        const auto earlier = "Note: your earlier " + tool + " call, which Hocket didn't answer in time, was ";

        if (late.contains ("error"))
        {
            if (changes)
                notes.push_back (earlier + "answered after all, with an error: " + errorMessage (late));

            continue;
        }

        const auto& result = late.at ("result");

        if (! result.is_object() || ! result.contains ("content") || ! result.at ("content").is_array())
            continue;

        const auto& content = result.at ("content");
        const auto isError = result.contains ("isError") && result.at ("isError") == true;

        for (std::size_t i = 0; i < content.size(); ++i)
        {
            if (! content[i].is_object() || ! content[i].contains ("text") || ! content[i].at ("text").is_string())
                continue;

            const auto text = content[i].at ("text").get<std::string>();

            if (i == 0 && changes)
                notes.push_back (earlier + (isError ? "answered after all, with an error: " : "carried out after all: ") + text.substr (0, text.find ('\n')));
            else if (text.starts_with ("Note: ")) // what Hocket had to tell the client, an interrupted transaction say
                notes.push_back (text);
        }
    }

    return notes;
}

std::string Bridge::connect()
{
    // Read on every call: a restarted DAW has a new port and token, and the
    // connection to one that has just stopped may not have noticed yet.
    const auto info = api::runningInstance (options.tokenFile);

    if (info && info->token == lastToken && api.isOpen())
        return {};

    api.close();
    unanswered.clear(); // their answers would come on the connection just closed

    if (! info)
    {
        const auto stale = api::readTokenFile (options.tokenFile);
        log (stale ? "the token file names " + stale->program + " (process " + std::to_string (stale->processId) + "), which isn't running"
                   : "no token file at " + utf8FromPath (options.tokenFile));
        return notRunning;
    }

    const auto where = "port " + std::to_string (info->port);

    if (const auto error = api.connect (info->port, options.connectTimeout); ! error.empty())
    {
        log ("couldn't connect to " + info->program + " on " + where + ": " + error);
        return notRunning;
    }

    Json hello { { "token", info->token },
                 { "version", options.version },
                 { "fingerprint", options.fingerprint },
                 { "client", fitName (options.name.empty() ? authorName (clientName) : options.name) },
                 { "session", options.session } };

    if (const auto label = fitName (options.label); ! label.empty())
        hello["label"] = label;

    const auto response = api.request ("hello", hello, options.replyTimeout);

    if (response.status != api::Client::Status::answered)
    {
        api.close();
        log (info->program + " on " + where + " didn't answer hello");
        return "Hocket is running but didn't answer within " + seconds (options.replyTimeout) + "; try again, or restart Hocket if this keeps happening.";
    }

    if (response.message.contains ("error"))
    {
        // Hocket closes the connection itself; this stops IXWebSocket's thread.
        api.close();
        const auto message = errorMessage (response.message);
        log (info->program + " on " + where + " refused hello: " + message);

        // A Hocket from before a change to hello refuses the new params.
        const auto& error = response.message.at ("error");
        const auto mismatch = error.is_object() && error.contains ("code") && error.at ("code") == invalidParams;

        return "Hocket refused hocket-mcp's connection: " + message
             + (mismatch ? " hocket-mcp and Hocket may come from different builds: rebuild both from the same source, then restart the MCP client." : "");
    }

    restarted = restarted || (! lastToken.empty() && lastToken != info->token);
    lastToken = info->token;

    const auto& result = response.message.contains ("result") ? response.message.at ("result") : Json::object();
    log ("connected to " + info->program + " on " + where + " as " + (result.contains ("author") ? dump (result.at ("author")) : hello.at ("client").dump()));
    return {};
}

void Bridge::log (const std::string& message) const
{
    if (options.log)
        options.log (message);
}

//==============================================================================
std::string authorName (std::string_view clientName)
{
    if (clientName == "claude-code")
        return "Claude";

    // History's words for the reader and everyone else are no client's name (SPEC §3.1).
    const auto fitted = fitName (clientName);
    return fitted.empty() || commands::isReservedName (fitted) ? "MCP client" : fitted;
}

std::string fitName (std::string_view text)
{
    return project::authorNameText (text, maxNameLength);
}

std::string workingFolderName()
{
    std::error_code error;
    const auto folder = std::filesystem::current_path (error);
    return error ? std::string() : fitName (utf8FromPath (folder.filename()));
}

LineRead readMessageLine (std::istream& in, std::string& line, std::size_t maxBytes)
{
    line.clear();
    auto* buffer = in.rdbuf();
    bool any = false;
    bool tooLong = false;

    for (auto c = buffer->sbumpc(); c != std::char_traits<char>::eof(); c = buffer->sbumpc())
    {
        any = true;

        if (c == '\n')
            return tooLong ? LineRead::tooLong : LineRead::line;

        if (line.size() < maxBytes)
            line += static_cast<char> (c);
        else
            tooLong = true;
    }

    in.setstate (std::ios::eofbit);
    return ! any ? LineRead::end : tooLong ? LineRead::tooLong : LineRead::line;
}
}
