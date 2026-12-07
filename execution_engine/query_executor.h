#pragma once

#include <cstddef>
#include <string>

#include "execution_engine/engine_interface.h"
#include "execution_engine/storage_adapter.h"
#include "semantic_analyzer/ast.h"
#include "semantic_analyzer/catalog.h"

namespace engine {

// Implementacion real y thread-safe de IQueryEngine:
// Lexer -> Parser LL(1) -> SemanticAnalyzer -> StorageAdapter (SeqScan / BTree) -> ExpressionEvaluator -> Proyeccion.
class QueryExecutor : public IQueryEngine {
public:
    explicit QueryExecutor(const std::string& schemaPath,
                           size_t pageSize = kDefaultPageSize);

    QueryResult executeSQL(const std::string& sql) const override;

    const semantic::CatalogManager& catalog() const { return catalog_; }

private:
    bool tryExtractPrimaryKeyLookup(const semantic::SelectStmtNode& stmt,
                                    int32_t& outKey) const;

    semantic::CatalogManager catalog_;
    StorageAdapter storage_;
};

} // namespace engine
