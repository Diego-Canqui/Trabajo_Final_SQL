#include "execution_engine/query_executor.h"
#include "tcp_server.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace {

std::atomic<bool> gStopRequested{false};

void handleSignal(int) {
    gStopRequested.store(true);
}

void printUsage(const char* prog) {
    std::cout << "Uso: " << prog << " [--port <puerto>] [--schema <ruta>] [--quiet]\n"
              << "  --port    Puerto TCP de escucha (default: 5432)\n"
              << "  --schema  Ruta al archivo schema.csv (default: data/schema.csv)\n"
              << "  --quiet   Reduce logs de conexiones\n";
}

} // namespace

int main(int argc, char* argv[]) {
    std::uint16_t port = 5432;
    std::string schemaPath = "data/schema.csv";
    bool verbose = true;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        }
        if (arg == "--port" && i + 1 < argc) {
            long p = std::strtol(argv[++i], nullptr, 10);
            if (p <= 0 || p > 65535) {
                std::cerr << "Puerto invalido.\n";
                return 1;
            }
            port = static_cast<std::uint16_t>(p);
        } else if (arg == "--schema" && i + 1 < argc) {
            schemaPath = argv[++i];
        } else if (arg == "--quiet") {
            verbose = false;
        } else {
            std::cerr << "Argumento desconocido: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, handleSignal);
#ifdef SIGTERM
    std::signal(SIGTERM, handleSignal);
#endif

    std::unique_ptr<engine::QueryExecutor> engine;
    try {
        engine = std::make_unique<engine::QueryExecutor>(schemaPath);
    } catch (const std::exception& ex) {
        std::cerr << "[db_server] Error al inicializar QueryExecutor: " << ex.what() << "\n";
        return 1;
    }

    network::TCPServer server(port, *engine, verbose);

    std::string err;
    if (!server.startBackground(&err)) {
        std::cerr << "[db_server] Error al iniciar servidor: " << err << "\n";
        return 1;
    }

    std::cout << "[db_server] Escuchando en puerto " << server.port()
              << " (schema: " << schemaPath << ", modo: QueryExecutor)\n";

    while (!gStopRequested.load() && server.isRunning()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "\n[db_server] Deteniendo servidor...\n";
    server.stop();
    std::cout << "[db_server] Servidor detenido correctamente.\n";
    return 0;
}
