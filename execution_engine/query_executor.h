#pragma once

#include <cstddef>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>

#include "execution_engine/engine_interface.h"
#include "execution_engine/storage_adapter.h"
#include "semantic_analyzer/ast.h"
#include "semantic_analyzer/catalog.h"

namespace engine {

// Implementacion real, persistente y thread-safe de IQueryEngine:
// Lexer -> Parser LL(1) -> SemanticAnalyzer -> StorageAdapter (SeqScan / BTree / HeapFile) -> Proyeccion.
// Soporta SELECT, INSERT, CREATE TABLE, CREATE DATABASE, USE, SHOW TABLES y SHOW DATABASES.
class QueryExecutor : public IQueryEngine {
public:
    explicit QueryExecutor(const std::string& schemaPath,
                           size_t pageSize = kDefaultPageSize);

    QueryResult executeSQL(const std::string& sql) const override;

    const semantic::CatalogManager& catalog() const;
    std::string activeDatabaseName() const;

private:
    struct DatabaseContext {
        std::string name;
        std::string dirPath;
        std::string schemaPath;
        semantic::CatalogManager catalog;
        std::unique_ptr<StorageAdapter> storage;
    };

    bool tryExtractPrimaryKeyLookup(const DatabaseContext& db,
                                    const semantic::SelectStmtNode& stmt,
                                    int32_t& outKey) const;

    QueryResult executeSelect(const DatabaseContext& db,
                              semantic::SelectStmtNode& stmt) const;
    QueryResult executeInsert(const DatabaseContext& db,
                              semantic::InsertStmtNode& stmt) const;
    QueryResult executeCreateTable(DatabaseContext& db,
                                   semantic::CreateTableStmtNode& stmt) const;
    QueryResult executeCreateDatabase(const semantic::CreateDatabaseStmtNode& stmt) const;
    QueryResult executeUseDatabase(const semantic::UseDatabaseStmtNode& stmt) const;
    QueryResult executeShowTables(const DatabaseContext& db) const;
    QueryResult executeShowDatabases() const;

    void loadExistingDatabases();

    std::string rootDataDir_;
    size_t pageSize_;

    mutable std::shared_mutex dbMutex_;
    mutable std::unordered_map<std::string, std::unique_ptr<DatabaseContext>> databases_;
    mutable std::string activeDbKey_;
};

} // namespace engine
