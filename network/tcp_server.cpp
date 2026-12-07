#include "tcp_server.h"

#include "protocol.h"

#include <exception>
#include <iostream>
#include <vector>

namespace network {

TCPServer::TCPServer(std::uint16_t port, const engine::IQueryEngine& engine,
                     bool verbose)
    : requestedPort_(port), engine_(engine), verbose_(verbose) {}

TCPServer::~TCPServer() {
    stop();
}

bool TCPServer::start(std::string* outError) {
    if (running_.load()) {
        return true;
    }

    try {
        ensureNetworkInit();
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }

    SocketHandle sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == kInvalidSocket) {
        if (outError) *outError = "socket() fallo: " + lastSocketErrorString();
        return false;
    }

    int opt = 1;
#ifdef _WIN32
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(requestedPort_);

    if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        if (outError) *outError = "bind() fallo: " + lastSocketErrorString();
        closeSocket(sock);
        return false;
    }

    if (listen(sock, 64) != 0) {
        if (outError) *outError = "listen() fallo: " + lastSocketErrorString();
        closeSocket(sock);
        return false;
    }

    sockaddr_in bound{};
#ifdef _WIN32
    int boundLen = sizeof(bound);
#else
    socklen_t boundLen = sizeof(bound);
#endif
    if (getsockname(sock, reinterpret_cast<sockaddr*>(&bound), &boundLen) == 0) {
        boundPort_ = ntohs(bound.sin_port);
    } else {
        boundPort_ = requestedPort_;
    }

    listenSock_.store(sock);
    running_.store(true);
    return true;
}

void TCPServer::run() {
    if (!running_.load() && !start()) {
        return;
    }
    acceptLoop();
}

bool TCPServer::startBackground(std::string* outError) {
    if (!start(outError)) {
        return false;
    }
    acceptThread_ = std::thread(&TCPServer::acceptLoop, this);
    return true;
}

void TCPServer::stop() {
    bool expected = true;
    running_.compare_exchange_strong(expected, false);

    SocketHandle ls = listenSock_.exchange(kInvalidSocket);
    if (ls != kInvalidSocket) {
        shutdownSocket(ls);
        closeSocket(ls);
    }

    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }

    std::vector<std::thread> toJoin;
    {
        std::lock_guard<std::mutex> lock(sessionsMutex_);
        for (auto& kv : activeSockets_) {
            shutdownSocket(kv.second);
        }
        activeSockets_.clear();
        for (auto& kv : workerThreads_) {
            if (kv.second.joinable()) {
                toJoin.push_back(std::move(kv.second));
            }
        }
        workerThreads_.clear();
        finishedFlags_.clear();
    }

    for (auto& t : toJoin) {
        if (t.joinable()) {
            t.join();
        }
    }
}

std::size_t TCPServer::activeConnections() const {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    return activeSockets_.size();
}

void TCPServer::acceptLoop() {
    while (running_.load()) {
        SocketHandle ls = listenSock_.load();
        if (ls == kInvalidSocket) {
            break;
        }
        sockaddr_in clientAddr{};
#ifdef _WIN32
        int addrLen = sizeof(clientAddr);
#else
        socklen_t addrLen = sizeof(clientAddr);
#endif
        SocketHandle clientSock =
            accept(ls, reinterpret_cast<sockaddr*>(&clientAddr), &addrLen);
        if (clientSock == kInvalidSocket) {
            if (!running_.load()) {
                break;
            }
            if (isInterrupted()) {
                continue;
            }
            if (verbose_) {
                std::cerr << "[db_server] accept() error: "
                          << lastSocketErrorString() << "\n";
            }
            break;
        }

        char ipBuf[INET_ADDRSTRLEN] = "unknown";
        inet_ntop(AF_INET, &clientAddr.sin_addr, ipBuf, sizeof(ipBuf));
        std::string peer =
            std::string(ipBuf) + ":" + std::to_string(ntohs(clientAddr.sin_port));

        reapFinishedThreads();

        std::lock_guard<std::mutex> lock(sessionsMutex_);
        if (!running_.load()) {
            closeSocket(clientSock);
            break;
        }

        std::uint64_t sid = nextSessionId_++;
        activeSockets_[sid] = clientSock;
        finishedFlags_[sid] = false;
        workerThreads_[sid] =
            std::thread(&TCPServer::handleClient, this, sid, clientSock, peer);
    }
}

void TCPServer::handleClient(std::uint64_t sessionId, SocketHandle clientSock,
                             std::string peerAddr) {
    if (verbose_) {
        std::cout << "[db_server] Cliente conectado #" << sessionId << " (" << peerAddr
                  << ")\n";
    }

    try {
        while (running_.load()) {
            std::string sql;
            RecvStatus status = recvQueryRequest(clientSock, sql);
            if (status == RecvStatus::Closed) {
                break;
            }
            if (status == RecvStatus::Error) {
                if (verbose_ && running_.load()) {
                    std::cerr << "[db_server] Error de lectura en sesion #"
                              << sessionId << " (" << peerAddr << ")\n";
                }
                break;
            }

            engine::QueryResult result;
            try {
                result = engine_.executeSQL(sql);
            } catch (const std::exception& ex) {
                result.ok = false;
                result.errorStage = "EXECUTION";
                result.errorMessage =
                    std::string("Excepcion interna del motor: ") + ex.what();
            } catch (...) {
                result.ok = false;
                result.errorStage = "EXECUTION";
                result.errorMessage = "Excepcion desconocida en el motor.";
            }

            if (!sendQueryResponse(clientSock, result)) {
                if (verbose_ && running_.load()) {
                    std::cerr << "[db_server] Cliente #" << sessionId
                              << " desconectado al enviar respuesta.\n";
                }
                break;
            }
        }
    } catch (const std::exception& ex) {
        if (verbose_) {
            std::cerr << "[db_server] Fallo aislado en sesion #" << sessionId
                      << ": " << ex.what() << "\n";
        }
    } catch (...) {
        if (verbose_) {
            std::cerr << "[db_server] Fallo desconocido aislado en sesion #"
                      << sessionId << "\n";
        }
    }

    unregisterClientSocket(sessionId);
    closeSocket(clientSock);

    if (verbose_) {
        std::cout << "[db_server] Cliente desconectado #" << sessionId << " ("
                  << peerAddr << ")\n";
    }
}

void TCPServer::unregisterClientSocket(std::uint64_t sessionId) {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    activeSockets_.erase(sessionId);
    auto it = finishedFlags_.find(sessionId);
    if (it != finishedFlags_.end()) {
        it->second = true;
    }
}

void TCPServer::reapFinishedThreads() {
    std::vector<std::thread> finished;
    {
        std::lock_guard<std::mutex> lock(sessionsMutex_);
        for (auto it = finishedFlags_.begin(); it != finishedFlags_.end();) {
            if (it->second) {
                auto thIt = workerThreads_.find(it->first);
                if (thIt != workerThreads_.end()) {
                    finished.push_back(std::move(thIt->second));
                    workerThreads_.erase(thIt);
                }
                it = finishedFlags_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& t : finished) {
        if (t.joinable()) {
            t.join();
        }
    }
}

} // namespace network
