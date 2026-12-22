#include "session/ApiService.h"

#include "core/Paths.h"
#include "platform/Platform.h"

#include <juce_events/juce_events.h>

namespace hocket::session
{
ApiService::ApiService (commands::CommandBus& bus, api::HandlerOptions handlerOptions, api::ServerOptions serverOptions)
    : handler (bus, std::move (handlerOptions)),
      server (handler, [] (std::function<void()> function) { juce::MessageManager::callAsync (std::move (function)); }, std::move (serverOptions))
{
}

ApiService::~ApiService()
{
    if (! tokenFile.empty())
        api::removeTokenFile (tokenFile, info);
}

ApiService::Started ApiService::start (commands::CommandBus& bus, const Instance& instance, const std::string& localUser, const std::string& serverName,
                                       Say say, api::ServerOptions ports)
{
    const auto token = api::makeToken();

    if (token.empty())
        return { {}, "couldn't get random bytes from the OS for the API's token" };

    const auto log = [say] (const std::string& line) { say ({ "API: " + line }); };

    api::HandlerOptions handlerOptions;
    handlerOptions.token = token;
    handlerOptions.serverName = serverName;
    handlerOptions.localUser = localUser;
    handlerOptions.log = log;
    ports.log = log;

    std::unique_ptr<ApiService> service (new ApiService (bus, std::move (handlerOptions), std::move (ports)));

    if (auto error = service->server.start(); ! error.empty())
        return { {}, std::move (error) };

    service->info = { service->port(), token, platform::currentProcessId(), platform::currentProgramName() };

    if (const auto error = api::writeTokenFile (instance.tokenFile(), service->info); ! error.empty())
        return { {}, "couldn't write the API's token file: " + error };

    service->tokenFile = instance.tokenFile();
    say ({ "API: ws://127.0.0.1:" + std::to_string (service->port()) + " (token in " + utf8FromPath (service->tokenFile) + ")" });
    return { std::move (service), {} };
}

void ApiService::checkClients()
{
    handler.checkIdle();
    server.closeSilentConnections();
}
}
