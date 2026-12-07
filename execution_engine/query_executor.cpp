#include "execution_engine/query_executor.h"

#include <chrono>
#include <filesystem>
#include <limits>
#include <sstream>
#include <stdexcept>

#include "execution_engine/expression_evaluator.h"
#include "lexer/lexer.h"
#include "semantic_analyzer/ast_builder.h"
#include "semantic_analyzer/semantic_analyzer.h"

namespace engine {

namespace {

std::string parentDirOf(const std::string& path) {
    namespace fs = std::filesystem;
    fs::path p(path);
    if (p.has_parent_path()) {
        return p.parent_path().string();
    }
    return "";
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

} // namespace

QueryExecutor::QueryExecutor(const std::string& schemaPath, size_t pageSize)
    : catalog_(),
      storage_(catalog_, parentDirOf(schemaPath), pageSize) {
    if (!catalog_.loadFromCSV(schemaPath)) {
        throw std::runtime_error("QueryExecutor: no se pudo cargar el catalogo desde '" + schemaPath + "'.");
    }
}

bool QueryExecutor::tryExtractPrimaryKeyLookup(const semantic::SelectStmtNode& stmt,
                                               int32_t& outKey) const {
    if (!stmt.whereClause) return false;

    const auto* bin = dynamic_cast<const semantic::BinaryExprNode*>(stmt.whereClause.get());
    if (!bin || bin->category != semantic::BinaryExprNode::OpCategory::RELATIONAL || bin->op != "=") {
        return false;
    }

    const semantic::TableMetadata* tableMeta = catalog_.getTable(stmt.tableName);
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

    const semantic::ColumnMetadata* colMeta = catalog_.getColumn(stmt.tableName, colNode->name);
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
    if (!buildRes.success || !buildRes.ast) {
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

    // 3. Analisis semantico contra el catalogo
    semantic::SemanticAnalyzer analyzer(catalog_, semantic::DuplicatePolicy::REJECT_ERROR);
    std::vector<semantic::SemanticError> semErrors;
    std::vector<semantic::SemanticError> semWarnings;
    if (!analyzer.analyzeAST(*buildRes.ast, semErrors, semWarnings)) {
        std::ostringstream semErrStream;
        for (size_t i = 0; i < semErrors.size(); ++i) {
            if (i > 0) semErrStream << "; ";
            semErrStream << semErrors[i].format();
        }
        result.ok = false;
        result.errorStage = "SEMANTIC";
        result.errorMessage = semErrStream.str();
        return finalize(std::move(result));
    }

    // 4. Ejecucion sobre disco + evaluacion AST + proyeccion SELECT
    try {
        const semantic::SelectStmtNode& stmt = *buildRes.ast;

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
        if (tryExtractPrimaryKeyLookup(stmt, pkKey) &&
            storage_.indexScanByPrimaryKey(stmt.tableName, pkKey, indexedTuples)) {
            for (const auto& tuple : indexedTuples) {
                if (ExpressionEvaluator::evaluatePredicate(stmt.whereClause.get(), tuple)) {
                    result.rows.push_back(projectTuple(tuple, colIndices));
                }
            }
            result.ok = true;
            return finalize(std::move(result));
        }

        // Ruta general: SeqScan thread-safe con evaluacion en postorden de WHERE
        auto scanner = storage_.openScan(stmt.tableName);
        Tuple tuple;
        while (scanner->next(tuple)) {
            if (ExpressionEvaluator::evaluatePredicate(stmt.whereClause.get(), tuple)) {
                result.rows.push_back(projectTuple(tuple, colIndices));
            }
        }

        result.ok = true;
        return finalize(std::move(result));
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
