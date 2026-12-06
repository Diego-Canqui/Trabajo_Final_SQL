#pragma once

#include "../execution_engine/engine_interface.h"
#include "socket_compat.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace network {

class TCPServer {
public:
    TCPServer(std::uint16_t port, const engine::IQueryEngine& engine,
              bool verbose = true);
    ~TCPServer();

    TCPServer(const TCPServer&) = delete;
    TCPServer& operator=(const TCPServer&) = delete;

    // Abre el socket de escucha y enlaza al puerto (0 permite puerto efimero).
    bool start(std::string* outError = nullptr);

    // Bucle bloqueante de aceptacion de clientes hasta que se llame stop().
    void run();

    // Inicia run() en un hilo en segundo plano (util para pruebas).
    bool startBackground(std::string* outError = nullptr);

    // Detiene el servidor, cierra sockets activos y espera a los hilos cliente.
    void stop();

    std::uint16_t port() const { return boundPort_; }
    bool isRunning() const { return running_.load(); }
    std::size_t activeConnections() const;

private:
    SocketHandle listenSockValue() const { return listenSock_.load(); }
    void acceptLoop();
    void handleClient(std::uint64_t sessionId, SocketHandle clientSock,
                      std::string peerAddr);
    void unregisterClientSocket(std::uint64_t sessionId);
    void reapFinishedThreads();

    std::uint16_t requestedPort_;
    std::uint16_t boundPort_ = 0;
    const engine::IQueryEngine& engine_;
    bool verbose_;

    std::atomic<SocketHandle> listenSock_{kInvalidSocket};
    std::atomic<bool> running_{false};
    std::thread acceptThread_;

    mutable std::mutex sessionsMutex_;
    std::uint64_t nextSessionId_ = 1;
    std::unordered_map<std::uint64_t, SocketHandle> activeSockets_;
    std::unordered_map<std::uint64_t, std::thread> workerThreads_;
    std::unordered_map<std::uint64_t, bool> finishedFlags_;
};

} // namespace network
