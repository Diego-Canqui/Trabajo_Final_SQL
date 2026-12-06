#include "tcp_client.h"

#include "protocol.h"

#include <algorithm>
#include <exception>
#include <iomanip>
#include <sstream>
#include <vector>

namespace network {

TCPClient::~TCPClient() {
    disconnect();
}

bool TCPClient::connectTo(const std::string& host, std::uint16_t port,
                          std::string* outError) {
    disconnect();

    try {
        ensureNetworkInit();
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* res = nullptr;
    std::string portStr = std::to_string(port);
    int gai = getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res);
    if (gai != 0 || res == nullptr) {
        if (outError) {
            *outError = "No se pudo resolver '" + host + ":" + portStr + "'";
        }
        if (res) freeaddrinfo(res);
        return false;
    }

    SocketHandle connectedSock = kInvalidSocket;
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
        SocketHandle candidate =
            socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (candidate == kInvalidSocket) {
            continue;
        }
#ifdef _WIN32
        int addrLen = static_cast<int>(p->ai_addrlen);
#else
        socklen_t addrLen = static_cast<socklen_t>(p->ai_addrlen);
#endif
        if (connect(candidate, p->ai_addr, addrLen) == 0) {
            connectedSock = candidate;
            break;
        }
        closeSocket(candidate);
    }

    freeaddrinfo(res);

    if (connectedSock == kInvalidSocket) {
        if (outError) {
            *outError = "No se pudo conectar a " + host + ":" + portStr + " (" +
                        lastSocketErrorString() + ")";
        }
        return false;
    }

    sock_ = connectedSock;
    return true;
}

void TCPClient::disconnect() {
    if (sock_ != kInvalidSocket) {
        shutdownSocket(sock_);
        closeSocket(sock_);
        sock_ = kInvalidSocket;
    }
}

bool TCPClient::execute(const std::string& sql, engine::QueryResult& outResult,
                        std::string* outError) {
    if (sock_ == kInvalidSocket) {
        if (outError) *outError = "Cliente no conectado.";
        return false;
    }

    if (!sendQueryRequest(sock_, sql)) {
        if (outError) *outError = "Error al enviar consulta al servidor.";
        disconnect();
        return false;
    }

    RecvStatus status = recvQueryResponse(sock_, outResult);
    if (status == RecvStatus::Closed) {
        if (outError) *outError = "El servidor cerro la conexion.";
        disconnect();
        return false;
    }
    if (status == RecvStatus::Error) {
        if (outError) *outError = "Error al recibir respuesta del servidor.";
        disconnect();
        return false;
    }

    return true;
}

std::string TCPClient::formatResult(const engine::QueryResult& result) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2);

    if (!result.ok) {
        std::string stage = result.errorStage.empty() ? "UNKNOWN" : result.errorStage;
        oss << "[ERROR - " << stage << "] " << result.errorMessage << "\n"
            << "Tiempo: " << result.elapsedMs << " ms\n";
        return oss.str();
    }

    if (result.columns.empty()) {
        oss << "(Sin columnas) Tiempo: " << result.elapsedMs << " ms\n";
        return oss.str();
    }

    const std::size_t numCols = result.columns.size();
    std::vector<std::size_t> widths(numCols, 0);
    for (std::size_t c = 0; c < numCols; ++c) {
        widths[c] = result.columns[c].size();
    }
    for (const auto& row : result.rows) {
        for (std::size_t c = 0; c < numCols && c < row.size(); ++c) {
            widths[c] = std::max(widths[c], row[c].size());
        }
    }

    auto printBorder = [&]() {
        oss << '+';
        for (std::size_t c = 0; c < numCols; ++c) {
            oss << std::string(widths[c] + 2, '-') << '+';
        }
        oss << '\n';
    };

    auto printRow = [&](const std::vector<std::string>& vals) {
        oss << '|';
        for (std::size_t c = 0; c < numCols; ++c) {
            std::string cell = (c < vals.size()) ? vals[c] : "";
            oss << ' ' << cell << std::string(widths[c] - cell.size(), ' ') << " |";
        }
        oss << '\n';
    };

    printBorder();
    printRow(result.columns);
    printBorder();
    for (const auto& row : result.rows) {
        printRow(row);
    }
    if (!result.rows.empty()) {
        printBorder();
    }

    const std::size_t count = result.rows.size();
    oss << "(" << count << (count == 1 ? " fila" : " filas") << ") | Tiempo: "
        << result.elapsedMs << " ms\n";
    return oss.str();
}

} // namespace network
