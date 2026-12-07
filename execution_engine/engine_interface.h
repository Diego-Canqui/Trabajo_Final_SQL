#pragma once
#include <string>
#include <vector>

namespace engine {

struct QueryResult {
    bool ok = false;
    std::string errorStage;      // "", "LEXER", "PARSER", "SEMANTIC", "EXECUTION"
    std::string errorMessage;
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
    double elapsedMs = 0.0;
};

// Interfaz thread-safe: puede ser llamada simultaneamente desde N hilos cliente
class IQueryEngine {
public:
    virtual ~IQueryEngine() = default;
    virtual QueryResult executeSQL(const std::string& sql) const = 0;
};

} // namespace engine
