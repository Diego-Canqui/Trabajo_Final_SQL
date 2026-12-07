#pragma once

#include <cstdint>
#include <string>

#include "semantic_analyzer/ast.h"
#include "storage_engine/storage/Tuple.h"

namespace engine {

// Valor intermedio durante la evaluacion en postorden del AST.
struct EvalValue {
    enum class Kind { INT, FLOAT, VARCHAR, BOOLEAN };

    Kind kind = Kind::INT;
    int64_t intVal = 0;
    double floatVal = 0.0;
    bool boolVal = false;
    std::string strVal;

    static EvalValue makeInt(int64_t v);
    static EvalValue makeFloat(double v);
    static EvalValue makeVarChar(std::string v);
    static EvalValue makeBool(bool v);

    bool isNumeric() const { return kind == Kind::INT || kind == Kind::FLOAT; }
    double toDouble() const;
};

// Evaluador stateless (100% thread-safe) de expresiones del AST en postorden.
class ExpressionEvaluator {
public:
    static EvalValue evaluate(const semantic::ASTNode* node, const Tuple& tuple);
    static bool evaluatePredicate(const semantic::ASTNode* whereClause, const Tuple& tuple);

private:
    static EvalValue evaluateColumn(const semantic::ColumnNode& col, const Tuple& tuple);
    static EvalValue evaluateLiteral(const semantic::LiteralNode& lit);
    static EvalValue evaluateBinary(const semantic::BinaryExprNode& bin, const Tuple& tuple);
};

} // namespace engine
