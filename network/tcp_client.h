#pragma once

#include "../execution_engine/engine_interface.h"
#include "socket_compat.h"

#include <cstdint>
#include <string>

namespace network {

class TCPClient {
public:
    TCPClient() = default;
    ~TCPClient();

    TCPClient(const TCPClient&) = delete;
    TCPClient& operator=(const TCPClient&) = delete;

    bool connectTo(const std::string& host, std::uint16_t port,
                   std::string* outError = nullptr);
    void disconnect();
    bool isConnected() const { return sock_ != kInvalidSocket; }

    bool execute(const std::string& sql, engine::QueryResult& outResult,
                 std::string* outError = nullptr);

    // Formatea un QueryResult como tabla ASCII alineada o mensaje de error.
    static std::string formatResult(const engine::QueryResult& result);

private:
    SocketHandle sock_ = kInvalidSocket;
};

} // namespace network
