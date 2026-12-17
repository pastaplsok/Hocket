#include "api/Server.h"

#include "platform/Platform.h"

#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocketServer.h>

#include <atomic>
#include <map>

namespace hocket::api
{
namespace
{
    constexpr auto host = "127.0.0.1";
    constexpr int handshakeTimeoutSeconds = 3;
    constexpr int noPings = -1;

    // IXWebSocket's server sends in blocking mode, with no timeout by default,
    // so a client that stopped reading would hang the message thread on its
    // reply. With this, the connection is closed instead.
    constexpr int sendTimeoutSeconds = 2;

    // WebSocket close codes 1008, policy violation, and 1011, internal error.
    constexpr std::uint16_t refusedCloseCode = 1008;
    constexpr std::uint16_t internalErrorCloseCode = 1011;

    // Any web page can open a WebSocket to 127.0.0.1, and browsers always send
    // the page's origin: "https://example.com", "null" for a local file, or an
    // extension's. A page is never loaded from a ws:// URL, so those come from
    // native clients: IXWebSocket's client sends its own URL as the origin
    // unless told otherwise, and some clients send none.
    bool isFromWebPage (const ix::WebSocketHttpHeaders& headers)
    {
        const auto origin = headers.find ("Origin");
        return origin != headers.end() && ! origin->second.starts_with ("ws://") && ! origin->second.starts_with ("wss://");
    }

    // What both a connection's IXWebSocket thread and the message thread know of it.
    struct ConnectionFlags
    {
        std::atomic<bool> spoke { false };         // set on IXWebSocket's thread as a message arrives
        std::atomic<bool> helloAnswered { false }; // set on the message thread once its hello is answered, before the answer goes

        // The server's count of connections waiting for hello's answer
        // (SPEC §6.3), and whether this one is in it.
        std::shared_ptr<std::atomic<int>> waiting;
        std::atomic<bool> counted { false };

        // Takes a place among those waiting, if there's one free.
        bool startWaiting (int most)
        {
            if (waiting->fetch_add (1) >= most)
            {
                waiting->fetch_sub (1);
                return false;
            }

            counted = true;
            return true;
        }

        // Gives the place back, once: when hello is answered, or the connection closes.
        void stopWaiting()
        {
            if (counted.exchange (false))
                waiting->fetch_sub (1);
        }
    };
}

//==============================================================================
// The message thread's side. Callbacks posted from IXWebSocket's threads reach
// it through a weak_ptr, so any still queued when the server goes do nothing.
struct Server::Connections
{
    struct Socket
    {
        std::weak_ptr<ix::WebSocket> socket;
        std::chrono::steady_clock::time_point opened;
        std::shared_ptr<ConnectionFlags> flags;
        bool closing = false;
    };

    Handler& handler;
    std::function<void (const std::string&)> log;
    std::map<int, Socket> sockets;

    void opened (int id, std::weak_ptr<ix::WebSocket> socket, std::shared_ptr<ConnectionFlags> flags)
    {
        sockets.emplace (id, Socket { std::move (socket), std::chrono::steady_clock::now(), std::move (flags) });
        handler.connectionOpened (id);
    }

    // These run on the message thread, where an exception would end the
    // program. The handler answers its own; anything else closes the connection.
    void received (int id, const std::string& text)
    {
        answer (id, [this, id, &text] { return handler.handleMessage (id, text); });
    }

    // One over maxMessageBytes, or over maxHelloBytes before hello is
    // answered, which isn't passed on whole.
    void receivedOversized (int id, std::size_t bytes, const std::string& start)
    {
        answer (id, [this, id, bytes, &start] { return handler.handleOversized (id, bytes, start); });
    }

    void answer (int id, const std::function<Reply()>& handle)
    {
        const auto connection = sockets.find (id);

        if (connection == sockets.end())
            return;

        const auto socket = connection->second.socket.lock();
        const auto flags = connection->second.flags;

        try
        {
            const auto reply = handle();

            // From now on its messages are passed on whole (SPEC §6.3): said
            // before the answer goes, so whatever the client sends after it
            // finds it said.
            if (! flags->helloAnswered && handler.saidHello (id))
            {
                flags->helloAnswered = true;
                flags->stopWaiting();
            }

            if (socket != nullptr)
            {
                if (! reply.text.empty())
                    socket->sendText (reply.text);

                if (reply.close)
                    socket->close (refusedCloseCode, "refused; the last message says why");
            }
        }
        catch (...)
        {
            internalError ("answering a message", socket);
        }
    }

    // Those that have sent nothing in `timeout` since they opened (SPEC §6.3).
    void closeSilent (std::chrono::milliseconds timeout)
    {
        const auto now = std::chrono::steady_clock::now();

        for (auto& [id, connection] : sockets)
        {
            if (connection.closing || connection.flags->spoke.load() || now - connection.opened < timeout)
                continue;

            connection.closing = true;

            try
            {
                if (const auto socket = connection.socket.lock())
                    socket->close (refusedCloseCode, "nothing was sent: hello must come first, within seconds of connecting");

                write ("closed a connection that sent nothing in " + std::to_string (timeout.count()) + " ms; hello must come first");
            }
            catch (...)
            {
                internalError ("closing a silent connection", nullptr);
            }
        }
    }

    void closed (int id)
    {
        try
        {
            if (sockets.erase (id) > 0)
                handler.connectionClosed (id);
        }
        catch (...)
        {
            internalError ("closing a connection", nullptr);
        }
    }

    void internalError (const std::string& during, const std::shared_ptr<ix::WebSocket>& socket) const
    {
        try
        {
            write ("internal error while " + during);

            if (socket != nullptr)
                socket->close (internalErrorCloseCode, "Hocket hit an internal error");
        }
        catch (...)
        {
        }
    }

    void write (const std::string& message) const
    {
        if (log)
            log (message);
    }
};

//==============================================================================
Server::Server (Handler& handler, PostToMessageThread postToMessageThread, ServerOptions serverOptions)
    : connections (std::make_shared<Connections> (Connections { handler, serverOptions.log, {} })),
      post (std::move (postToMessageThread)),
      options (std::move (serverOptions))
{
}

Server::~Server()
{
    // Closes every connection and joins IXWebSocket's threads, so nothing more is posted.
    if (server != nullptr)
        server->stop();

    server.reset();
    connections.reset();

    if (netSystemStarted)
        ix::uninitNetSystem();
}

void Server::closeSilentConnections()
{
    if (connections != nullptr)
        connections->closeSilent (options.helloTimeout);
}

std::size_t Server::largestPassedOn() const
{
    return largest->load();
}

std::string Server::start()
{
    if (! netSystemStarted)
        netSystemStarted = ix::initNetSystem();

    const auto lastPort = options.firstPort + options.portsToTry - 1;
    std::string lastError;

    for (auto port = options.firstPort; port <= lastPort; ++port)
    {
        // IXWebSocket's own bind can't tell (see platform::isTcpPortFree).
        if (! platform::isTcpPortFree (port))
            continue;

        auto candidate = std::make_unique<ix::WebSocketServer> (port, host, ix::SocketServer::kDefaultTcpBacklog, ix::SocketServer::kDefaultMaxConnections,
                                                                handshakeTimeoutSeconds, ix::SocketServer::kDefaultAddressFamily, noPings,
                                                                sendTimeoutSeconds);
        candidate->disablePerMessageDeflate();

        const std::weak_ptr<Connections> weakConnections = connections;
        const auto send = post;

        candidate->setLogCallback ([weakConnections, send] (ix::LogLevel, const std::string& message)
        {
            send ([weakConnections, message]
            {
                if (const auto shared = weakConnections.lock())
                    shared->write ("WebSocket: " + message);
            });
        });

        candidate->setOnConnectionCallback ([weakConnections, send, largestPassedOn = largest, waiting = std::make_shared<std::atomic<int>> (0),
                                             mostWaiting = options.maxConnectionsBeforeHello, nextId = std::make_shared<std::atomic<int>> (1)] (
                                                std::weak_ptr<ix::WebSocket> socket, std::shared_ptr<ix::ConnectionState>)
        {
            const auto id = nextId->fetch_add (1);
            const auto webSocket = socket.lock();
            const auto flags = std::make_shared<ConnectionFlags>();
            flags->waiting = waiting;

            if (webSocket == nullptr)
                return;

            // IXWebSocket delivers a Close inside its transport's lock: post;
            // never close or send on the socket from the callback (DEPENDENCIES.md,
            // "IXWebSocket: Hocket's fork"). The Open case may: it comes from
            // connectToSocket, outside that lock.
            webSocket->setOnMessageCallback ([weakConnections, send, largestPassedOn, mostWaiting, socket, id, flags] (const ix::WebSocketMessagePtr& message)
            {
                switch (message->type)
                {
                    case ix::WebSocketMessageType::Open:
                    {
                        // The token keeps web pages out anyway; this turns them away before
                        // they can try one.
                        if (isFromWebPage (message->openInfo.headers))
                        {
                            if (const auto refused = socket.lock())
                                refused->close (refusedCloseCode, "Hocket's API doesn't accept connections from web pages");

                            send ([weakConnections, page = message->openInfo.headers.at ("Origin")]
                            {
                                if (const auto shared = weakConnections.lock())
                                    shared->write ("refused a connection from a web page (" + page + ")");
                            });

                            return;
                        }

                        // Only a few may wait to say hello at once (SPEC §6.3): IXWebSocket
                        // buffers whatever each is sent, and holds one of its 128 places for it.
                        if (! flags->startWaiting (mostWaiting))
                        {
                            if (const auto refused = socket.lock())
                                refused->close (refusedCloseCode, "too many connections are waiting to say hello; try again in a few seconds");

                            send ([weakConnections, mostWaiting]
                            {
                                if (const auto shared = weakConnections.lock())
                                    shared->write ("refused a connection: " + std::to_string (mostWaiting) + " others were waiting to say hello");
                            });

                            return;
                        }

                        send ([weakConnections, socket, id, flags]
                        {
                            if (const auto shared = weakConnections.lock())
                                shared->opened (id, socket, flags);
                        });
                        break;
                    }

                    case ix::WebSocketMessageType::Message:
                    {
                        flags->spoke = true;

                        const auto passedOn = [&largestPassedOn] (std::size_t bytes)
                        {
                            for (auto seen = largestPassedOn->load(); bytes > seen && ! largestPassedOn->compare_exchange_weak (seen, bytes);)
                            {
                            }
                        };

                        // Too big to take, or bigger than a hello before hello is answered
                        // (SPEC §6.3): only its size and its start, for its ID, go to the
                        // message thread, which refuses it.
                        if (const auto bytes = message->str.size(); bytes > maxMessageBytes || (! flags->helloAnswered && bytes > maxHelloBytes))
                        {
                            passedOn (std::min (bytes, maxHelloBytes));
                            send ([weakConnections, id, bytes, start = message->str.substr (0, maxHelloBytes)]
                            {
                                if (const auto shared = weakConnections.lock())
                                    shared->receivedOversized (id, bytes, start);
                            });
                            break;
                        }

                        passedOn (message->str.size());
                        send ([weakConnections, id, text = message->str]
                        {
                            if (const auto shared = weakConnections.lock())
                                shared->received (id, text);
                        });
                        break;
                    }

                    case ix::WebSocketMessageType::Close:
                    case ix::WebSocketMessageType::Error:
                        flags->stopWaiting();
                        send ([weakConnections, id]
                        {
                            if (const auto shared = weakConnections.lock())
                                shared->closed (id);
                        });
                        break;

                    case ix::WebSocketMessageType::Ping:
                    case ix::WebSocketMessageType::Pong:
                    case ix::WebSocketMessageType::Fragment:
                        break;
                }
            });
        });

        if (const auto [listening, error] = candidate->listen(); ! listening)
        {
            lastError = error;
            continue;
        }

        candidate->start();
        server = std::move (candidate);
        listeningPort = port;
        return {};
    }

    return "couldn't start the API: ports " + std::to_string (options.firstPort) + " to " + std::to_string (lastPort)
         + " are all in use" + (lastError.empty() ? std::string() : " (" + lastError + ")");
}
}
