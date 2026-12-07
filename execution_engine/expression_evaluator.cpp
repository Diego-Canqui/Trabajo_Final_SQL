#include "execution_engine/expression_evaluator.h"

#include <cmath>
#include <stdexcept>
#include <utility>

#include "semantic_analyzer/semantic_types.h"

namespace engine {

EvalValue EvalValue::makeInt(int64_t v) {
    EvalValue out;
    out.kind = Kind::INT;
    out.intVal = v;
    return out;
}

EvalValue EvalValue::makeFloat(double v) {
    EvalValue out;
    out.kind = Kind::FLOAT;
    out.floatVal = v;
    return out;
}

EvalValue EvalValue::makeVarChar(std::string v) {
    EvalValue out;
    out.kind = Kind::VARCHAR;
    out.strVal = std::move(v);
    return out;
}

EvalValue EvalValue::makeBool(bool v) {
    EvalValue out;
    out.kind = Kind::BOOLEAN;
    out.boolVal = v;
    return out;
}

double EvalValue::toDouble() const {
    if (kind == Kind::FLOAT) return floatVal;
    if (kind == Kind::INT) return static_cast<double>(intVal);
    throw std::runtime_error("Conversion numerica invalida en evaluacion de expresion.");
}

namespace {

template <typename T>
bool compareValues(const T& a, const T& b, const std::string& op) {
    if (op == "=")  return a == b;
    if (op == "<>" || op == "!=") return a != b;
    if (op == "<")  return a < b;
    if (op == ">")  return a > b;
    if (op == "<=") return a <= b;
    if (op == ">=") return a >= b;
    throw std::runtime_error("Operador relacional no soportado: '" + op + "'.");
}

std::string stripSingleQuotes(const std::string& raw) {
    if (raw.size() >= 2 && raw.front() == '\'' && raw.back() == '\'') {
        return raw.substr(1, raw.size() - 2);
    }
    return raw;
}

} // namespace

EvalValue ExpressionEvaluator::evaluate(const semantic::ASTNode* node, const Tuple& tuple) {
    if (!node) {
        throw std::runtime_error("Nodo AST nulo durante evaluacion.");
    }

    if (const auto* col = dynamic_cast<const semantic::ColumnNode*>(node)) {
        return evaluateColumn(*col, tuple);
    }
    if (const auto* lit = dynamic_cast<const semantic::LiteralNode*>(node)) {
        return evaluateLiteral(*lit);
    }
    if (const auto* bin = dynamic_cast<const semantic::BinaryExprNode*>(node)) {
        return evaluateBinary(*bin, tuple);
    }

    throw std::runtime_error("Tipo de nodo AST no soportado en ejecucion: " + node->nodeName());
}

bool ExpressionEvaluator::evaluatePredicate(const semantic::ASTNode* whereClause, const Tuple& tuple) {
    if (!whereClause) {
        return true;
    }
    const EvalValue val = evaluate(whereClause, tuple);
    if (val.kind != EvalValue::Kind::BOOLEAN) {
        throw std::runtime_error("La clausula WHERE no evaluo a BOOLEAN.");
    }
    return val.boolVal;
}

EvalValue ExpressionEvaluator::evaluateColumn(const semantic::ColumnNode& col, const Tuple& tuple) {
    if (col.ordinalPosition <= 0) {
        throw std::runtime_error("Posicion ordinal invalida para la columna '" + col.name + "'.");
    }
    const size_t idx = static_cast<size_t>(col.ordinalPosition - 1);
    if (idx >= tuple.fieldCount()) {
        throw std::runtime_error("Indice de columna fuera de rango en tupla para '" + col.name + "'.");
    }

    const Value& v = tuple.at(idx);
    switch (v.kind()) {
        case ValueKind::Int:     return EvalValue::makeInt(v.asInt());
        case ValueKind::Float:   return EvalValue::makeFloat(v.asFloat());
        case ValueKind::VarChar: return EvalValue::makeVarChar(v.asVarChar());
        case ValueKind::Bool:    return EvalValue::makeBool(v.asBool());
    }
    throw std::runtime_error("Tipo de Value desconocido en columna '" + col.name + "'.");
}

EvalValue ExpressionEvaluator::evaluateLiteral(const semantic::LiteralNode& lit) {
    switch (lit.literalType) {
        case semantic::DataType::INT:
            return EvalValue::makeInt(std::stoll(lit.rawValue));
        case semantic::DataType::FLOAT:
            return EvalValue::makeFloat(std::stod(lit.rawValue));
        case semantic::DataType::VARCHAR:
            return EvalValue::makeVarChar(stripSingleQuotes(lit.rawValue));
        case semantic::DataType::BOOLEAN: {
            const std::string lower = semantic::toLowerAscii(lit.rawValue);
            if (lower == "true" || lower == "1") return EvalValue::makeBool(true);
            if (lower == "false" || lower == "0") return EvalValue::makeBool(false);
            throw std::runtime_error("Literal booleano invalido: '" + lit.rawValue + "'.");
        }
        case semantic::DataType::UNKNOWN:
            break;
    }
    throw std::runtime_error("Tipo de literal no soportado: '" + lit.rawValue + "'.");
}

EvalValue ExpressionEvaluator::evaluateBinary(const semantic::BinaryExprNode& bin, const Tuple& tuple) {
    // Operadores logicos con cortocircuito
    if (bin.category == semantic::BinaryExprNode::OpCategory::LOGICAL) {
        const EvalValue lhs = evaluate(bin.left.get(), tuple);
        if (lhs.kind != EvalValue::Kind::BOOLEAN) {
            throw std::runtime_error("Operando izquierdo no booleano en operador logico '" + bin.op + "'.");
        }
        if (bin.op == "AND") {
            if (!lhs.boolVal) return EvalValue::makeBool(false);
            const EvalValue rhs = evaluate(bin.right.get(), tuple);
            if (rhs.kind != EvalValue::Kind::BOOLEAN) {
                throw std::runtime_error("Operando derecho no booleano en operador AND.");
            }
            return EvalValue::makeBool(rhs.boolVal);
        }
        if (bin.op == "OR") {
            if (lhs.boolVal) return EvalValue::makeBool(true);
            const EvalValue rhs = evaluate(bin.right.get(), tuple);
            if (rhs.kind != EvalValue::Kind::BOOLEAN) {
                throw std::runtime_error("Operando derecho no booleano en operador OR.");
            }
            return EvalValue::makeBool(rhs.boolVal);
        }
        throw std::runtime_error("Operador logico no soportado: '" + bin.op + "'.");
    }

    // Evaluacion en postorden: primero izquierdo, luego derecho
    const EvalValue lhs = evaluate(bin.left.get(), tuple);
    const EvalValue rhs = evaluate(bin.right.get(), tuple);

    if (bin.category == semantic::BinaryExprNode::OpCategory::ARITHMETIC) {
        if (!lhs.isNumeric() || !rhs.isNumeric()) {
            throw std::runtime_error("Operandos no numericos en expresion aritmetica '" + bin.op + "'.");
        }

        const bool useFloat = (lhs.kind == EvalValue::Kind::FLOAT ||
                               rhs.kind == EvalValue::Kind::FLOAT ||
                               bin.hasImplicitCoercion);
        if (useFloat) {
            const double a = lhs.toDouble();
            const double b = rhs.toDouble();
            if (bin.op == "+") return EvalValue::makeFloat(a + b);
            if (bin.op == "-") return EvalValue::makeFloat(a - b);
            if (bin.op == "*") return EvalValue::makeFloat(a * b);
            if (bin.op == "/") {
                if (b == 0.0) {
                    throw std::runtime_error("Division por cero en expresion WHERE.");
                }
                return EvalValue::makeFloat(a / b);
            }
        } else {
            const int64_t a = lhs.intVal;
            const int64_t b = rhs.intVal;
            if (bin.op == "+") return EvalValue::makeInt(a + b);
            if (bin.op == "-") return EvalValue::makeInt(a - b);
            if (bin.op == "*") return EvalValue::makeInt(a * b);
            if (bin.op == "/") {
                if (b == 0) {
                    throw std::runtime_error("Division por cero en expresion WHERE.");
                }
                return EvalValue::makeInt(a / b);
            }
        }
        throw std::runtime_error("Operador aritmetico no soportado: '" + bin.op + "'.");
    }

    if (bin.category == semantic::BinaryExprNode::OpCategory::RELATIONAL) {
        if (lhs.isNumeric() && rhs.isNumeric()) {
            if (lhs.kind == EvalValue::Kind::FLOAT || rhs.kind == EvalValue::Kind::FLOAT) {
                return EvalValue::makeBool(compareValues(lhs.toDouble(), rhs.toDouble(), bin.op));
            }
            return EvalValue::makeBool(compareValues(lhs.intVal, rhs.intVal, bin.op));
        }
        if (lhs.kind == EvalValue::Kind::VARCHAR && rhs.kind == EvalValue::Kind::VARCHAR) {
            return EvalValue::makeBool(compareValues(lhs.strVal, rhs.strVal, bin.op));
        }
        if (lhs.kind == EvalValue::Kind::BOOLEAN && rhs.kind == EvalValue::Kind::BOOLEAN) {
            return EvalValue::makeBool(compareValues(lhs.boolVal, rhs.boolVal, bin.op));
        }
        throw std::runtime_error("Tipos incompatibles en comparacion relacional '" + bin.op + "'.");
    }

    throw std::runtime_error("Categoria de operador binario desconocida.");
}

} // namespace engine
