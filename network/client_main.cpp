#include "tcp_client.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <io.h>
#define ISATTY _isatty
#define FILENO _fileno
#else
#include <unistd.h>
#define ISATTY isatty
#define FILENO fileno
#endif

namespace {

std::string trim(const std::string& s) {
    std::size_t first = 0;
    while (first < s.size() && std::isspace(static_cast<unsigned char>(s[first]))) {
        ++first;
    }
    std::size_t last = s.size();
    while (last > first && std::isspace(static_cast<unsigned char>(s[last - 1]))) {
        --last;
    }
    return s.substr(first, last - first);
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool isQuitCommand(const std::string& raw) {
    std::string t = toLower(trim(raw));
    if (!t.empty() && t.back() == ';') {
        t.pop_back();
        t = trim(t);
    }
    return t == "exit" || t == "quit" || t == "\\q";
}

bool isListTablesCommand(const std::string& raw) {
    std::string t = toLower(trim(raw));
    if (!t.empty() && t.back() == ';') {
        t.pop_back();
        t = trim(t);
    }
    return t == "\\dt";
}

bool isHelpCommand(const std::string& raw) {
    std::string t = toLower(trim(raw));
    if (!t.empty() && t.back() == ';') {
        t.pop_back();
        t = trim(t);
    }
    return t == "\\h" || t == "\\?" || t == "help";
}

void printHelp() {
    std::cout << "\nComandos disponibles:\n"
              << "  \\dt                                  Lista las tablas de la base de datos activa\n"
              << "  \\h                                   Muestra esta ayuda\n"
              << "  \\q | exit | quit                     Cierra el cliente\n\n"
              << "Sentencias SQL soportadas (terminadas en ';'):\n"
              << "  SHOW DATABASES;                      Lista las bases de datos existentes\n"
              << "  SHOW TABLES;                         Lista las tablas de la BD activa\n"
              << "  CREATE DATABASE <nombre>;            Crea una nueva base de datos persistente\n"
              << "  USE <nombre>;                        Cambia la base de datos activa\n"
              << "  CREATE TABLE <t> (c1 INT PRIMARY KEY, c2 VARCHAR, c3 FLOAT, c4 BOOL);\n"
              << "  INSERT INTO <t> VALUES (v1, v2, ...);\n"
              << "  INSERT INTO <t> (c1, c2, ...) VALUES (v1, v2, ...);\n"
              << "  SELECT * | c1, c2 FROM <t> [WHERE <condicion>];\n\n";
}

// Extrae sentencias terminadas en ';' ignorando punto y coma dentro de comillas simples.
std::vector<std::string> extractStatements(std::string& buffer, bool& inString) {
    std::vector<std::string> stmts;
    std::size_t start = 0;
    for (std::size_t i = 0; i < buffer.size(); ++i) {
        char ch = buffer[i];
        if (ch == '\'') {
            inString = !inString;
        } else if (ch == ';' && !inString) {
            std::string stmt = trim(buffer.substr(start, i - start + 1));
            if (!stmt.empty()) {
                stmts.push_back(stmt);
            }
            start = i + 1;
        }
    }
    buffer = buffer.substr(start);
    return stmts;
}

void printUsage(const char* prog) {
    std::cerr << "Uso: " << prog << " [ip] [puerto] [--exec \"<sql>\"]\n"
              << "Ejemplo: " << prog << " 127.0.0.1 5432\n";
}

} // namespace

int main(int argc, char* argv[]) {
    std::string host = "127.0.0.1";
    std::uint16_t port = 5432;
    std::string execSql;
    int positional = 0;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        }
        if (arg == "--exec" && i + 1 < argc) {
            execSql = argv[++i];
            continue;
        }
        if (positional == 0) {
            host = arg;
            ++positional;
        } else if (positional == 1) {
            long p = std::strtol(arg.c_str(), nullptr, 10);
            if (p <= 0 || p > 65535) {
                std::cerr << "Puerto invalido: " << arg << "\n";
                return 1;
            }
            port = static_cast<std::uint16_t>(p);
            ++positional;
        } else {
            printUsage(argv[0]);
            return 1;
        }
    }

    network::TCPClient client;
    std::string err;
    if (!client.connectTo(host, port, &err)) {
        std::cerr << "[db_client] " << err << "\n";
        return 1;
    }

    if (!execSql.empty()) {
        engine::QueryResult res;
        if (!client.execute(execSql, res, &err)) {
            std::cerr << "[db_client] " << err << "\n";
            return 1;
        }
        std::cout << network::TCPClient::formatResult(res);
        return res.ok ? 0 : 2;
    }

    const bool interactive = ISATTY(FILENO(stdin)) != 0;
    if (interactive) {
        std::cout << "==========================================================\n"
                  << "  Motor SQL Cliente-Servidor  (" << host << ":" << port << ")\n"
                  << "  Escribe SQL terminado en ';' | '\\dt' tablas | '\\h' ayuda | '\\q' salir\n"
                  << "==========================================================\n";
    }

    std::string buffer;
    bool inString = false;
    std::string line;

    while (true) {
        if (interactive) {
            std::cout << (trim(buffer).empty() ? "sql> " : "...> ") << std::flush;
        }

        if (!std::getline(std::cin, line)) {
            break;
        }

        if (trim(buffer).empty()) {
            if (isQuitCommand(line)) {
                break;
            }
            if (isHelpCommand(line)) {
                printHelp();
                continue;
            }
            if (isListTablesCommand(line)) {
                engine::QueryResult res;
                if (!client.execute("SHOW TABLES;", res, &err)) {
                    std::cerr << "[db_client] " << err << "\n";
                    return 1;
                }
                std::cout << network::TCPClient::formatResult(res);
                continue;
            }
        }

        if (!buffer.empty()) {
            buffer.push_back('\n');
        }
        buffer += line;

        std::vector<std::string> stmts = extractStatements(buffer, inString);
        for (const auto& stmt : stmts) {
            if (isQuitCommand(stmt)) {
                client.disconnect();
                return 0;
            }
            engine::QueryResult res;
            if (!client.execute(stmt, res, &err)) {
                std::cerr << "[db_client] " << err << "\n";
                return 1;
            }
            std::cout << network::TCPClient::formatResult(res);
        }
    }

    std::string leftover = trim(buffer);
    if (!leftover.empty() && !isQuitCommand(leftover)) {
        engine::QueryResult res;
        if (!client.execute(leftover, res, &err)) {
            std::cerr << "[db_client] " << err << "\n";
            return 1;
        }
        std::cout << network::TCPClient::formatResult(res);
    }

    client.disconnect();
    return 0;
}
