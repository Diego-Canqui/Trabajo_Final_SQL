#include "execution_engine/query_executor.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "execution_engine/expression_evaluator.h"
#include "lexer/lexer.h"
#include "semantic_analyzer/ast_builder.h"
#include "semantic_analyzer/semantic_analyzer.h"
#include "storage_engine/storage/Tuple.h"
#include "storage_engine/storage/Value.h"

namespace engine {

namespace {

std::string parentDirOf(const std::string& path) {
    namespace fs = std::filesystem;
    fs::path p(path);
    if (p.has_parent_path()) {
        return p.parent_path().string();
    }
    return ".";
}

std::string stripSingleQuotes(const std::string& raw) {
    if (raw.size() >= 2 && raw.front() == '\'' && raw.back() == '\'') {
        return raw.substr(1, raw.size() - 2);
    }
    return raw;
}

std::vector<std::string> projectTuple(const Tuple& tuple, const std::vector<size_t>& colIndices) {
    std::vector<std::string> row;
    row.reserve(colIndices.size());
    for (size_t idx : colIndices) {
        if (idx >= tuple.fieldCount()) {
            throw std::runtime_error("Tupla en disco tiene menos columnas que las declaradas en el catalogo.");
        }
        row.push_back(tuple.at(idx).toString());
    }
    return row;
}

std::string formatSemanticErrors(const std::vector<semantic::SemanticError>& errors) {
    std::ostringstream oss;
    for (size_t i = 0; i < errors.size(); ++i) {
        if (i > 0) oss << "; ";
        oss << errors[i].format();
    }
    return oss.str();
}

} // namespace

QueryExecutor::QueryExecutor(const std::string& schemaPath, size_t pageSize)
    : rootDataDir_(parentDirOf(schemaPath)),
      pageSize_(pageSize),
      activeDbKey_("default") {
    auto defaultDb = std::make_unique<DatabaseContext>();
    defaultDb->name = "default";
    defaultDb->dirPath = rootDataDir_;
    defaultDb->schemaPath = schemaPath;

    if (!defaultDb->catalog.loadFromCSV(schemaPath)) {
        throw std::runtime_error("QueryExecutor: no se pudo cargar el catalogo desde '" + schemaPath + "'.");
    }
    defaultDb->storage = std::make_unique<StorageAdapter>(defaultDb->catalog, defaultDb->dirPath, pageSize_);
    databases_.emplace("default", std::move(defaultDb));

    loadExistingDatabases();
}

void QueryExecutor::loadExistingDatabases() {
    namespace fs = std::filesystem;
    fs::path dbsRoot = fs::path(rootDataDir_) / "databases";
    std::error_code ec;
    if (!fs::exists(dbsRoot, ec) || !fs::is_directory(dbsRoot, ec) || ec) {
        return;
    }

    for (const auto& entry : fs::directory_iterator(dbsRoot, ec)) {
        if (ec) break;
        if (!entry.is_directory()) continue;

        const std::string dbName = entry.path().filename().string();
        const std::string dbKey = semantic::toLowerAscii(dbName);
        if (dbKey.empty() || dbKey == "default" || databases_.count(dbKey) > 0) {
            continue;
        }

        fs::path schemaFile = entry.path() / "schema.csv";
        if (!fs::exists(schemaFile, ec) || ec) {
            continue;
        }

        auto ctx = std::make_unique<DatabaseContext>();
        ctx->name = dbName;
        ctx->dirPath = entry.path().string();
        ctx->schemaPath = schemaFile.string();
        if (!ctx->catalog.loadFromCSVAllowEmpty(ctx->schemaPath)) {
            continue;
        }
        ctx->storage = std::make_unique<StorageAdapter>(ctx->catalog, ctx->dirPath, pageSize_);
        databases_.emplace(dbKey, std::move(ctx));
    }
}

const semantic::CatalogManager& QueryExecutor::catalog() const {
    std::shared_lock<std::shared_mutex> lock(dbMutex_);
    return databases_.at(activeDbKey_)->catalog;
}

std::string QueryExecutor::activeDatabaseName() const {
    std::shared_lock<std::shared_mutex> lock(dbMutex_);
    return databases_.at(activeDbKey_)->name;
}

bool QueryExecutor::tryExtractPrimaryKeyLookup(const DatabaseContext& db,
                                               const semantic::SelectStmtNode& stmt,
                                               int32_t& outKey) const {
    if (!stmt.whereClause) return false;

    const auto* bin = dynamic_cast<const semantic::BinaryExprNode*>(stmt.whereClause.get());
    if (!bin || bin->category != semantic::BinaryExprNode::OpCategory::RELATIONAL || bin->op != "=") {
        return false;
    }

    const semantic::TableMetadata* tableMeta = db.catalog.getTable(stmt.tableName);
    if (!tableMeta) return false;

    const auto* leftCol = dynamic_cast<const semantic::ColumnNode*>(bin->left.get());
    const auto* rightLit = dynamic_cast<const semantic::LiteralNode*>(bin->right.get());

    const auto* rightCol = dynamic_cast<const semantic::ColumnNode*>(bin->right.get());
    const auto* leftLit = dynamic_cast<const semantic::LiteralNode*>(bin->left.get());

    const semantic::ColumnNode* colNode = nullptr;
    const semantic::LiteralNode* litNode = nullptr;

    if (leftCol && rightLit) {
        colNode = leftCol;
        litNode = rightLit;
    } else if (rightCol && leftLit) {
        colNode = rightCol;
        litNode = leftLit;
    } else {
        return false;
    }

    if (litNode->literalType != semantic::DataType::INT) {
        return false;
    }

    const semantic::ColumnMetadata* colMeta = db.catalog.getColumn(stmt.tableName, colNode->name);
    if (!colMeta || !colMeta->isPrimaryKey || colMeta->type != semantic::DataType::INT) {
        return false;
    }

    try {
        const long long parsed = std::stoll(litNode->rawValue);
        if (parsed < std::numeric_limits<int32_t>::min() ||
            parsed > std::numeric_limits<int32_t>::max()) {
            return false;
        }
        outKey = static_cast<int32_t>(parsed);
        return true;
    } catch (...) {
        return false;
    }
}

QueryResult QueryExecutor::executeSelect(const DatabaseContext& db,
                                         semantic::SelectStmtNode& stmt) const {
    QueryResult result;

    semantic::SemanticAnalyzer analyzer(db.catalog, semantic::DuplicatePolicy::REJECT_ERROR);
    std::vector<semantic::SemanticError> semErrors;
    std::vector<semantic::SemanticError> semWarnings;
    if (!analyzer.analyzeAST(stmt, semErrors, semWarnings)) {
        result.ok = false;
        result.errorStage = "SEMANTIC";
        result.errorMessage = formatSemanticErrors(semErrors);
        return result;
    }

    result.columns.reserve(stmt.projections.size());
    std::vector<size_t> colIndices;
    colIndices.reserve(stmt.projections.size());

    for (const auto& col : stmt.projections) {
        if (!col || col->ordinalPosition <= 0) {
            throw std::runtime_error("Proyeccion invalida en AST decorado.");
        }
        result.columns.push_back(col->name);
        colIndices.push_back(static_cast<size_t>(col->ordinalPosition - 1));
    }

    // Ruta rapida: IndexScan con BTree cuando WHERE es igualdad exacta por PK INT
    int32_t pkKey = 0;
    std::vector<Tuple> indexedTuples;
    if (tryExtractPrimaryKeyLookup(db, stmt, pkKey) &&
        db.storage->indexScanByPrimaryKey(stmt.tableName, pkKey, indexedTuples)) {
        for (const auto& tuple : indexedTuples) {
            if (ExpressionEvaluator::evaluatePredicate(stmt.whereClause.get(), tuple)) {
                result.rows.push_back(projectTuple(tuple, colIndices));
            }
        }
        result.ok = true;
        return result;
    }

    // Ruta general: SeqScan thread-safe con evaluacion en postorden de WHERE
    auto scanner = db.storage->openScan(stmt.tableName);
    Tuple tuple;
    while (scanner->next(tuple)) {
        if (ExpressionEvaluator::evaluatePredicate(stmt.whereClause.get(), tuple)) {
            result.rows.push_back(projectTuple(tuple, colIndices));
        }
    }

    result.ok = true;
    return result;
}

QueryResult QueryExecutor::executeInsert(const DatabaseContext& db,
                                         semantic::InsertStmtNode& stmt) const {
    QueryResult result;

    semantic::SemanticAnalyzer analyzer(db.catalog, semantic::DuplicatePolicy::REJECT_ERROR);
    std::vector<semantic::SemanticError> semErrors;
    if (!analyzer.analyzeInsertAST(stmt, semErrors)) {
        result.ok = false;
        result.errorStage = "SEMANTIC";
        result.errorMessage = formatSemanticErrors(semErrors);
        return result;
    }

    const semantic::TableMetadata* tableMeta = db.catalog.getTable(stmt.tableName);
    if (!tableMeta) {
        throw std::runtime_error("Tabla '" + stmt.tableName + "' no encontrada en el catalogo.");
    }

    Tuple tuple;
    bool hasIntPk = false;
    int32_t pkValue = 0;

    for (size_t i = 0; i < tableMeta->orderedColumns.size(); ++i) {
        const auto& col = tableMeta->orderedColumns[i];
        const auto* lit = stmt.values[i].get();
        if (!lit) {
            throw std::runtime_error("Valor nulo inesperado en INSERT.");
        }

        switch (col.type) {
            case semantic::DataType::INT: {
                long long parsed = std::stoll(lit->rawValue);
                if (parsed < std::numeric_limits<int32_t>::min() ||
                    parsed > std::numeric_limits<int32_t>::max()) {
                    throw std::runtime_error("Entero fuera de rango de 32 bits en columna '" + col.name + "'.");
                }
                int32_t val32 = static_cast<int32_t>(parsed);
                tuple.append(Value(val32));
                if (col.isPrimaryKey) {
                    hasIntPk = true;
                    pkValue = val32;
                }
                break;
            }
            case semantic::DataType::FLOAT: {
                double d = std::stod(lit->rawValue);
                tuple.append(Value(d));
                break;
            }
            case semantic::DataType::VARCHAR: {
                tuple.append(Value(stripSingleQuotes(lit->rawValue)));
                break;
            }
            case semantic::DataType::BOOLEAN: {
                std::string lower = semantic::toLowerAscii(lit->rawValue);
                tuple.append(Value(lower == "true" || lower == "1"));
                break;
            }
            case semantic::DataType::UNKNOWN:
                throw std::runtime_error("Tipo de columna desconocido en '" + col.name + "'.");
        }
    }

    const RowID rid = db.storage->insertTuple(tableMeta->name, tuple, hasIntPk, pkValue);

    result.ok = true;
    result.columns = {"status", "database", "table", "page_id", "slot_id", "btree_pk"};
    result.rows.push_back({
        "OK - 1 fila insertada",
        db.name,
        tableMeta->name,
        std::to_string(rid.pageID),
        std::to_string(rid.slotID),
        hasIntPk ? std::to_string(pkValue) : "-"
    });
    return result;
}

QueryResult QueryExecutor::executeCreateTable(DatabaseContext& db,
                                              semantic::CreateTableStmtNode& stmt) const {
    QueryResult result;

    semantic::SemanticAnalyzer analyzer(db.catalog, semantic::DuplicatePolicy::REJECT_ERROR);
    std::vector<semantic::SemanticError> semErrors;
    if (!analyzer.analyzeCreateTableAST(stmt, semErrors)) {
        result.ok = false;
        result.errorStage = "SEMANTIC";
        result.errorMessage = formatSemanticErrors(semErrors);
        return result;
    }

    namespace fs = std::filesystem;
    const std::string normalizedName = semantic::toLowerAscii(stmt.tableName);
    const std::string tblPath = (fs::path(db.dirPath) / (normalizedName + ".tbl")).string();

    semantic::TableMetadata meta;
    meta.name = normalizedName;
    meta.storagePath = tblPath;

    bool hasIntPk = false;
    int pos = 1;
    for (const auto& colDef : stmt.columns) {
        semantic::ColumnMetadata col;
        col.name = colDef.name;
        col.tableName = normalizedName;
        col.ordinalPosition = pos++;
        col.type = colDef.type;
        col.isPrimaryKey = colDef.isPrimaryKey;
        col.isNullable = !colDef.isPrimaryKey;
        if (col.isPrimaryKey && col.type == semantic::DataType::INT) {
            hasIntPk = true;
        }
        meta.addColumn(col);
    }

    // 1. Crear archivos fisicos en disco (.tbl y .idx con raiz B+ vacia si tiene PK INT)
    db.storage->createTableStorage(tblPath, hasIntPk);

    // 2. Registrar en catalogo en memoria y persistir schema.csv
    db.catalog.addTable(meta);
    if (!db.catalog.saveToCSV(db.schemaPath)) {
        throw std::runtime_error("No se pudo persistir el catalogo actualizado en '" + db.schemaPath + "'.");
    }

    result.ok = true;
    result.columns = {"status", "database", "table", "columns", "btree_index"};
    result.rows.push_back({
        "OK - Tabla creada y persistida",
        db.name,
        meta.name,
        std::to_string(meta.orderedColumns.size()),
        hasIntPk ? "SI (.idx)" : "NO"
    });
    return result;
}

QueryResult QueryExecutor::executeCreateDatabase(const semantic::CreateDatabaseStmtNode& stmt) const {
    QueryResult result;
    const std::string dbKey = semantic::toLowerAscii(stmt.dbName);

    if (databases_.count(dbKey) > 0) {
        result.ok = false;
        result.errorStage = "SEMANTIC";
        result.errorMessage = "La base de datos '" + stmt.dbName + "' ya existe.";
        return result;
    }

    namespace fs = std::filesystem;
    fs::path dbDir = fs::path(rootDataDir_) / "databases" / dbKey;
    std::error_code ec;
    fs::create_directories(dbDir, ec);
    if (ec) {
        throw std::runtime_error("No se pudo crear el directorio de la base de datos: " + dbDir.string());
    }

    fs::path schemaFile = dbDir / "schema.csv";
    auto ctx = std::make_unique<DatabaseContext>();
    ctx->name = dbKey;
    ctx->dirPath = dbDir.string();
    ctx->schemaPath = schemaFile.string();
    if (!ctx->catalog.saveToCSV(ctx->schemaPath)) {
        throw std::runtime_error("No se pudo crear schema.csv en '" + ctx->schemaPath + "'.");
    }
    ctx->storage = std::make_unique<StorageAdapter>(ctx->catalog, ctx->dirPath, pageSize_);

    const std::string savedDir = ctx->dirPath;
    databases_.emplace(dbKey, std::move(ctx));

    result.ok = true;
    result.columns = {"status", "database", "path"};
    result.rows.push_back({
        "OK - Base de datos creada",
        dbKey,
        savedDir
    });
    return result;
}

QueryResult QueryExecutor::executeUseDatabase(const semantic::UseDatabaseStmtNode& stmt) const {
    QueryResult result;
    const std::string dbKey = semantic::toLowerAscii(stmt.dbName);

    auto it = databases_.find(dbKey);
    if (it == databases_.end()) {
        result.ok = false;
        result.errorStage = "SEMANTIC";
        result.errorMessage = "La base de datos '" + stmt.dbName + "' no existe.";
        return result;
    }

    activeDbKey_ = dbKey;
    result.ok = true;
    result.columns = {"status", "active_database", "tables"};
    result.rows.push_back({
        "OK - Base de datos seleccionada",
        it->second->name,
        std::to_string(it->second->catalog.tableCount())
    });
    return result;
}

QueryResult QueryExecutor::executeShowTables(const DatabaseContext& db) const {
    QueryResult result;
    result.ok = true;
    result.columns = {"database", "table", "columns", "rows", "primary_key", "btree_index"};

    for (const auto& tbl : db.catalog.listTables()) {
        std::string pkName = "-";
        for (const auto& col : tbl.orderedColumns) {
            if (col.isPrimaryKey) {
                pkName = col.name + " (" + semantic::dataTypeToString(col.type) + ")";
                break;
            }
        }
        const bool hasIdx = db.storage->hasPrimaryKeyIndex(tbl.name);
        const size_t rows = db.storage->tableRecordCount(tbl.name);

        result.rows.push_back({
            db.name,
            tbl.name,
            std::to_string(tbl.orderedColumns.size()),
            std::to_string(rows),
            pkName,
            hasIdx ? "SI (.idx)" : "NO"
        });
    }
    return result;
}

QueryResult QueryExecutor::executeShowDatabases() const {
    QueryResult result;
    result.ok = true;
    result.columns = {"database", "active", "tables", "path"};

    std::vector<std::string> keys;
    keys.reserve(databases_.size());
    for (const auto& kv : databases_) {
        keys.push_back(kv.first);
    }
    std::sort(keys.begin(), keys.end());

    for (const auto& key : keys) {
        const auto& db = *databases_.at(key);
        result.rows.push_back({
            db.name,
            (key == activeDbKey_) ? "*" : "",
            std::to_string(db.catalog.tableCount()),
            db.dirPath
        });
    }
    return result;
}

QueryResult QueryExecutor::executeSQL(const std::string& sql) const {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();

    auto finalize = [&](QueryResult res) -> QueryResult {
        const auto t1 = Clock::now();
        res.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    };

    QueryResult result;

    // 1. Analisis lexico
    Lexer lexer(sql);
    std::vector<Token> tokens = lexer.tokenize();

    std::ostringstream lexErrStream;
    bool hasLexError = false;
    for (const auto& tok : tokens) {
        if (tok.type == TokenType::ERROR) {
            if (hasLexError) lexErrStream << "; ";
            hasLexError = true;
            lexErrStream << "Error lexico [linea " << tok.line << ", columna " << tok.column << "]: "
                         << (tok.message.empty() ? ("token invalido '" + tok.lexeme + "'") : tok.message);
        }
    }
    if (hasLexError) {
        result.ok = false;
        result.errorStage = "LEXER";
        result.errorMessage = lexErrStream.str();
        return finalize(std::move(result));
    }

    // 2. Analisis sintactico LL(1) + construccion del AST
    semantic::ASTBuilder astBuilder;
    semantic::ASTBuildResult buildRes = astBuilder.buildFromTokens(tokens, false);
    if (!buildRes.success || !buildRes.rootNode()) {
        std::ostringstream parseErrStream;
        for (size_t i = 0; i < buildRes.parseResult.errors.size(); ++i) {
            if (i > 0) parseErrStream << "; ";
            parseErrStream << buildRes.parseResult.errors[i].format();
        }
        result.ok = false;
        result.errorStage = "PARSER";
        result.errorMessage = parseErrStream.str().empty()
                                  ? "Error sintactico al analizar la consulta SQL."
                                  : parseErrStream.str();
        return finalize(std::move(result));
    }

    // 3. Despacho de ejecucion segun tipo de sentencia con sincronizacion por BD y tabla
    try {
        if (buildRes.ast) {
            std::shared_lock<std::shared_mutex> dbLock(dbMutex_);
            const DatabaseContext& db = *databases_.at(activeDbKey_);
            return finalize(executeSelect(db, *buildRes.ast));
        }

        semantic::ASTNode* stmt = buildRes.statement.get();
        if (auto* ins = dynamic_cast<semantic::InsertStmtNode*>(stmt)) {
            std::shared_lock<std::shared_mutex> dbLock(dbMutex_);
            const DatabaseContext& db = *databases_.at(activeDbKey_);
            return finalize(executeInsert(db, *ins));
        }
        if (auto* ct = dynamic_cast<semantic::CreateTableStmtNode*>(stmt)) {
            std::unique_lock<std::shared_mutex> dbLock(dbMutex_);
            DatabaseContext& db = *databases_.at(activeDbKey_);
            return finalize(executeCreateTable(db, *ct));
        }
        if (auto* cdb = dynamic_cast<semantic::CreateDatabaseStmtNode*>(stmt)) {
            std::unique_lock<std::shared_mutex> dbLock(dbMutex_);
            return finalize(executeCreateDatabase(*cdb));
        }
        if (auto* useDb = dynamic_cast<semantic::UseDatabaseStmtNode*>(stmt)) {
            std::unique_lock<std::shared_mutex> dbLock(dbMutex_);
            return finalize(executeUseDatabase(*useDb));
        }
        if (dynamic_cast<semantic::ShowTablesStmtNode*>(stmt)) {
            std::shared_lock<std::shared_mutex> dbLock(dbMutex_);
            const DatabaseContext& db = *databases_.at(activeDbKey_);
            return finalize(executeShowTables(db));
        }
        if (dynamic_cast<semantic::ShowDatabasesStmtNode*>(stmt)) {
            std::shared_lock<std::shared_mutex> dbLock(dbMutex_);
            return finalize(executeShowDatabases());
        }

        throw std::runtime_error("Tipo de sentencia SQL no soportado.");
    } catch (const std::exception& ex) {
        result.ok = false;
        result.errorStage = "EXECUTION";
        result.errorMessage = ex.what();
        result.columns.clear();
        result.rows.clear();
        return finalize(std::move(result));
    }
}

} // namespace engine
