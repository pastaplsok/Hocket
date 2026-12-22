#pragma once

// The WebSocket API for MCP clients (SPEC §6.3), served for a session: the
// server, its handler on the session's bus, a new token, and the token file
// clients find them through, there as long as this is.
//
// Create and destroy it on the message thread, whose loop its requests run on.

#include "api/Handler.h"
#include "api/Server.h"
#include "api/TokenFile.h"
#include "session/Instance.h"
#include "session/Line.h"

#include <memory>
#include <string>

namespace hocket::session
{
    class ApiService
    {
    public:
        struct Started;

        // `localUser` is the person at the DAW's name, which no client may
        // show as, and `serverName` what hello's reply calls the program. The
        // ports are a test's to choose.
        static Started start (commands::CommandBus& bus, const Instance& instance, const std::string& localUser, const std::string& serverName, Say say,
                              api::ServerOptions ports = {});

        // Deletes the token file, unless another Hocket has replaced it since, then stops the server.
        ~ApiService();

        ApiService (const ApiService&) = delete;
        ApiService& operator= (const ApiService&) = delete;

        // Closes transactions left idle, and connections that never said
        // hello. Call it regularly.
        void checkClients();

        int port() const { return server.port(); }

    private:
        ApiService (commands::CommandBus&, api::HandlerOptions, api::ServerOptions);

        api::Handler handler;
        api::Server server;
        std::filesystem::path tokenFile; // once it's written
        api::ApiInfo info;
    };

    struct ApiService::Started
    {
        std::unique_ptr<ApiService> api;
        std::string problem; // without one: every port in use, say
    };
}
