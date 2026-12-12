#pragma once
#include <string>

// Todos los tipos de token que reconoce el analizador léxico
enum class TokenType {
    // Palabras reservadas
    SELECT_KW,
    FROM_KW,
    WHERE_KW,
    AND_KW,
    OR_KW,
    INSERT_KW,
    INTO_KW,
    VALUES_KW,
    CREATE_KW,
    TABLE_KW,
    DATABASE_KW,
    USE_KW,
    SHOW_KW,
    TABLES_KW,
    DATABASES_KW,
    PRIMARY_KW,
    KEY_KW,
    INT_KW,
    FLOAT_KW,
    VARCHAR_KW,
    BOOLEAN_KW,
    TRUE_KW,
    FALSE_KW,

    // Nombres de tablas, columnas, etc.
    IDENTIFIER,

    // Literales
    INTEGER,   // 18
    DECIMAL,   // 3.14
    STRING,    // 'hola'

    // Operadores relacionales
    EQUAL,         // =
    NOT_EQUAL,     // <> y !=
    LESS,          // <
    GREATER,       // >
    LESS_EQUAL,    // <=
    GREATER_EQUAL, // >=

    // Signos de puntuación y operadores aritméticos
    COMMA,      // ,
    SEMICOLON,  // ;
    STAR,       // *
    PLUS,       // +
    MINUS,      // -
    SLASH,      // /
    LPAREN,     // (
    RPAREN,     // )

    // No quedan más caracteres
    END_OF_FILE,

    //Error lexico
    ERROR
};

// Un token guarda su tipo, el texto original (lexema) y dónde empieza
struct Token {
    TokenType type;
    std::string lexeme;
    int line;
    int column;
    std::string message; 
};

// Convierte el tipo a texto para poder imprimirlo
inline std::string tokenTypeToString(TokenType type) {
    switch (type) {
        case TokenType::SELECT_KW:     return "SELECT_KW";
        case TokenType::FROM_KW:       return "FROM_KW";
        case TokenType::WHERE_KW:      return "WHERE_KW";
        case TokenType::AND_KW:        return "AND_KW";
        case TokenType::OR_KW:         return "OR_KW";
        case TokenType::INSERT_KW:     return "INSERT_KW";
        case TokenType::INTO_KW:       return "INTO_KW";
        case TokenType::VALUES_KW:     return "VALUES_KW";
        case TokenType::CREATE_KW:     return "CREATE_KW";
        case TokenType::TABLE_KW:      return "TABLE_KW";
        case TokenType::DATABASE_KW:   return "DATABASE_KW";
        case TokenType::USE_KW:        return "USE_KW";
        case TokenType::SHOW_KW:       return "SHOW_KW";
        case TokenType::TABLES_KW:     return "TABLES_KW";
        case TokenType::DATABASES_KW:  return "DATABASES_KW";
        case TokenType::PRIMARY_KW:    return "PRIMARY_KW";
        case TokenType::KEY_KW:        return "KEY_KW";
        case TokenType::INT_KW:        return "INT_KW";
        case TokenType::FLOAT_KW:      return "FLOAT_KW";
        case TokenType::VARCHAR_KW:    return "VARCHAR_KW";
        case TokenType::BOOLEAN_KW:    return "BOOLEAN_KW";
        case TokenType::TRUE_KW:       return "TRUE_KW";
        case TokenType::FALSE_KW:      return "FALSE_KW";
        case TokenType::IDENTIFIER:    return "IDENTIFIER";
        case TokenType::INTEGER:       return "INTEGER";
        case TokenType::DECIMAL:       return "DECIMAL";
        case TokenType::STRING:        return "STRING";
        case TokenType::EQUAL:         return "EQUAL";
        case TokenType::NOT_EQUAL:     return "NOT_EQUAL";
        case TokenType::LESS:          return "LESS";
        case TokenType::GREATER:       return "GREATER";
        case TokenType::LESS_EQUAL:    return "LESS_EQUAL";
        case TokenType::GREATER_EQUAL: return "GREATER_EQUAL";
        case TokenType::COMMA:         return "COMMA";
        case TokenType::SEMICOLON:     return "SEMICOLON";
        case TokenType::STAR:          return "STAR";
        case TokenType::PLUS:          return "PLUS";
        case TokenType::MINUS:         return "MINUS";
        case TokenType::SLASH:         return "SLASH";
        case TokenType::LPAREN:        return "LPAREN";
        case TokenType::RPAREN:        return "RPAREN";
        case TokenType::END_OF_FILE:   return "END_OF_FILE";
        case TokenType::ERROR:         return "ERROR";
    }
    return "UNKNOWN";
}
