#include "../network/mock_query_engine.h"
#include "../network/protocol.h"
#include "../network/tcp_client.h"
#include "../network/tcp_server.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void check(bool cond, const std::string& name) {
    if (cond) {
        ++gPassed;
        std::cout << "  [OK]    " << name << "\n";
    } else {
        ++gFailed;
        std::cout << "  [FALLO] " << name << "\n";
    }
}

struct SocketPair {
    network::SocketHandle client = network::kInvalidSocket;
    network::SocketHandle server = network::kInvalidSocket;

    ~SocketPair() {
        network::closeSocket(client);
        network::closeSocket(server);
    }
};

bool makeLoopbackPair(SocketPair& pair) {
    network::ensureNetworkInit();
    network::SocketHandle listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener == network::kInvalidSocket) return false;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;

    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(listener, 1) != 0) {
        network::closeSocket(listener);
        return false;
    }

#ifdef _WIN32
    int addrLen = sizeof(addr);
#else
    socklen_t addrLen = sizeof(addr);
#endif
    if (getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &addrLen) != 0) {
        network::closeSocket(listener);
        return false;
    }

    pair.client = socket(AF_INET, SOCK_STREAM, 0);
    if (pair.client == network::kInvalidSocket) {
        network::closeSocket(listener);
        return false;
    }

    if (connect(pair.client, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        network::closeSocket(listener);
        return false;
    }

    pair.server = accept(listener, nullptr, nullptr);
    network::closeSocket(listener);
    return pair.server != network::kInvalidSocket;
}

void testSerializationRoundTrip() {
    std::cout << "=== 1. Serializacion del Protocolo ===\n";

    std::string reqSql = "SELECT id, nombre\nFROM empleados WHERE nombre = 'a;b|c';";
    std::string reqPayload = network::encodeQueryRequest(reqSql);
    std::string decodedSql;
    check(network::decodeQueryRequest(reqPayload, decodedSql) && decodedSql == reqSql,
          "Request round-trip con saltos de linea y caracteres especiales");

    check(!network::decodeQueryRequest("bad", decodedSql),
          "Rechaza request corrupto");

    engine::QueryResult okRes;
    okRes.ok = true;
    okRes.elapsedMs = 12.345;
    okRes.columns = {"id", "nombre", "nota"};
    okRes.rows = {
        {"1", "Ana | Ruiz", ""},
        {"2", "Luis\nGomez", "semi;colon"}
    };
    engine::QueryResult decodedOk;
    std::string okPayload = network::encodeQueryResponse(okRes);
    check(network::decodeQueryResponse(okPayload, decodedOk) &&
              decodedOk.ok &&
              decodedOk.columns == okRes.columns &&
              decodedOk.rows == okRes.rows &&
              decodedOk.elapsedMs > 12.3 && decodedOk.elapsedMs < 12.4,
          "Response OK round-trip con celdas vacias y multilinea");

    engine::QueryResult zeroRows;
    zeroRows.ok = true;
    zeroRows.elapsedMs = 0.5;
    zeroRows.columns = {"id", "nombre"};
    zeroRows.rows = {};
    engine::QueryResult decodedZero;
    check(network::decodeQueryResponse(network::encodeQueryResponse(zeroRows), decodedZero) &&
              decodedZero.ok &&
              decodedZero.columns == zeroRows.columns &&
              decodedZero.rows.empty(),
          "Response OK con 0 filas");

    engine::QueryResult errRes;
    errRes.ok = false;
    errRes.errorStage = "SEMANTIC";
    errRes.errorMessage = "Columna desconocida 'foo'";
    errRes.elapsedMs = 1.25;
    engine::QueryResult decodedErr;
    check(network::decodeQueryResponse(network::encodeQueryResponse(errRes), decodedErr) &&
              !decodedErr.ok &&
              decodedErr.errorStage == errRes.errorStage &&
              decodedErr.errorMessage == errRes.errorMessage,
          "Response ERROR round-trip");

    check(!network::decodeQueryResponse(okPayload.substr(0, okPayload.size() - 2), decodedOk),
          "Rechaza response truncado");
}

void testFragmentedAndLargeFrames() {
    std::cout << "=== 2. Framing Fragmentado y Respuestas Grandes ===\n";

    SocketPair pair;
    check(makeLoopbackPair(pair), "Crea par de sockets loopback");
    if (pair.client == network::kInvalidSocket || pair.server == network::kInvalidSocket) {
        return;
    }

    // Construye una respuesta grande (1500 filas)
    engine::QueryResult large;
    large.ok = true;
    large.elapsedMs = 4.2;
    large.columns = {"id", "nombre", "salario", "activo"};
    for (int i = 0; i < 1500; ++i) {
        large.rows.push_back({
            std::to_string(i + 1),
            "Empleado_" + std::to_string(i + 1),
            "3500.50",
            (i % 2 == 0) ? "true" : "false"
        });
    }
    const std::string wire = network::encodeQueryResponse(large);
    std::uint32_t netLen = htonl(static_cast<std::uint32_t>(wire.size()));
    std::string fullFrame(reinterpret_cast<const char*>(&netLen), sizeof(netLen));
    fullFrame += wire;

    // Envia en fragmentos pequenos de 11 bytes para forzar recvAll en multiples lecturas
    std::thread sender([&]() {
        std::size_t pos = 0;
        while (pos < fullFrame.size()) {
            std::size_t chunk = std::min<std::size_t>(11, fullFrame.size() - pos);
            network::sendAll(pair.client, fullFrame.data() + pos, chunk);
            pos += chunk;
            if (pos < 200) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    });

    engine::QueryResult received;
    network::RecvStatus status = network::recvQueryResponse(pair.server, received);
    sender.join();

    check(status == network::RecvStatus::Ok &&
              received.ok &&
              received.rows.size() == 1500 &&
              received.rows.back()[0] == "1500",
          "Reensambla frame grande fragmentado (1500 filas)");

    // Cierre limpio debe reportar Closed
    network::shutdownSocket(pair.client);
    network::closeSocket(pair.client);
    pair.client = network::kInvalidSocket;

    std::string dummy;
    check(network::recvFrame(pair.server, dummy) == network::RecvStatus::Closed,
          "Detecta cierre limpio como RecvStatus::Closed");
}

void testServerConcurrencyAndFaultIsolation() {
    std::cout << "=== 3. Servidor Concurrente y Aislamiento de Fallos ===\n";

    network::MockQueryEngine mock;
    network::TCPServer server(0, mock, false);
    std::string err;
    check(server.startBackground(&err), "Inicia TCPServer en puerto efimero");
    if (!server.isRunning()) {
        return;
    }

    // Simula un cliente que envia cabecera parcial y muere abruptamente
    {
        network::SocketHandle badSock = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(server.port());
        if (badSock != network::kInvalidSocket &&
            connect(badSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            const char partial[2] = {0x00, 0x05};
            network::sendAll(badSock, partial, 2);
            network::closeSocket(badSock);
        }
    }

    constexpr int kNumClients = 8;
    constexpr int kQueriesPerClient = 25;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};

    std::vector<std::thread> clients;
    for (int tid = 0; tid < kNumClients; ++tid) {
        clients.emplace_back([&, tid]() {
            network::TCPClient client;
            std::string cerr;
            if (!client.connectTo("127.0.0.1", server.port(), &cerr)) {
                ++failureCount;
                return;
            }

            for (int q = 0; q < kQueriesPerClient; ++q) {
                engine::QueryResult res;
                std::string qerr;
                int kind = (tid + q) % 5;

                if (kind == 0) {
                    if (client.execute("SELECT * FROM empleados;", res, &qerr) &&
                        res.ok && res.rows.size() == 3 && res.columns[0] == "id") {
                        ++successCount;
                    } else {
                        ++failureCount;
                    }
                } else if (kind == 1) {
                    if (client.execute("SELECT * FROM departamentos;", res, &qerr) &&
                        res.ok && res.columns.size() == 4 && res.columns[2] == "presupuesto") {
                        ++successCount;
                    } else {
                        ++failureCount;
                    }
                } else if (kind == 2) {
                    if (client.execute("SELECT * FROM empleados WHERE id = -1;", res, &qerr) &&
                        res.ok && res.rows.empty()) {
                        ++successCount;
                    } else {
                        ++failureCount;
                    }
                } else if (kind == 3) {
                    if (client.execute("SELECT * FROM no_existe;", res, &qerr) &&
                        !res.ok && res.errorStage == "SEMANTIC") {
                        ++successCount;
                    } else {
                        ++failureCount;
                    }
                } else {
                    if (client.execute("INVALID SQL @;", res, &qerr) &&
                        !res.ok && res.errorStage == "LEXER") {
                        ++successCount;
                    } else {
                        ++failureCount;
                    }
                }
            }
            client.disconnect();
        });
    }

    for (auto& t : clients) {
        t.join();
    }

    check(failureCount.load() == 0 &&
              successCount.load() == kNumClients * kQueriesPerClient,
          "8 clientes concurrentes x 25 consultas sin mezcla de tramas ni fallos");

    server.stop();
    check(!server.isRunning(), "Servidor se detiene limpiamente");
}

void testClientFormatting() {
    std::cout << "=== 4. Formato de Tabla del Cliente ===\n";

    engine::QueryResult ok;
    ok.ok = true;
    ok.elapsedMs = 2.50;
    ok.columns = {"id", "nombre"};
    ok.rows = {{"1", "Ana"}};
    std::string table = network::TCPClient::formatResult(ok);
    check(table.find("| id | nombre |") != std::string::npos &&
              table.find("| 1  | Ana    |") != std::string::npos &&
              table.find("(1 fila)") != std::string::npos,
          "Formatea tabla alineada y conteo singular");

    engine::QueryResult empty;
    empty.ok = true;
    empty.elapsedMs = 0.75;
    empty.columns = {"id", "nombre"};
    std::string emptyStr = network::TCPClient::formatResult(empty);
    check(emptyStr.find("(0 filas)") != std::string::npos,
          "Formatea consulta valida con 0 filas");

    engine::QueryResult err;
    err.ok = false;
    err.errorStage = "PARSER";
    err.errorMessage = "Error de sintaxis";
    err.elapsedMs = 0.10;
    std::string errStr = network::TCPClient::formatResult(err);
    check(errStr.find("[ERROR - PARSER] Error de sintaxis") != std::string::npos,
          "Formatea mensaje de error con etapa");
}

} // namespace

int main() {
    testSerializationRoundTrip();
    testFragmentedAndLargeFrames();
    testServerConcurrencyAndFaultIsolation();
    testClientFormatting();

    std::cout << "\nResumen test_network: " << gPassed << " pasaron, " << gFailed
              << " fallaron.\n";
    return gFailed == 0 ? 0 : 1;
}
