// src/storage/Value.h                         [P1]
#pragma once

#include "common/Types.h"

#include <cstdint>
#include <string>
#include <vector>

// Formato en bytes: [tag: u8][len: u16][datos: len], little-endian.
// tag 0 = INT (len 4)
// tag 1 = VARCHAR (len arbitrario, sin terminador)
// tag 2 = FLOAT (len 8, IEEE-754 double little-endian)
// tag 3 = BOOLEAN (len 1, 0 = false, 1 = true)
class Value {
public:
    Value(int32_t v);
    Value(std::string v);
    Value(double v);
    Value(bool v);
    Value(const char*) = delete;

    ValueKind          kind() const;
    int32_t            asInt() const;            // assert kind == Int
    const std::string& asVarChar() const;         // assert kind == VarChar
    double             asFloat() const;           // assert kind == Float
    bool               asBool() const;            // assert kind == Bool
    std::string        toString() const;
    size_t             serializedSize() const;    // 3 + len
    void               serializeTo(std::vector<uint8_t>& out) const;

    // Mismo estilo que Tuple::deserialize: recibe el fin del buffer y avanza p.
    // Si el len declarado se pasa de `end`, devuelve Status::Corrupt.
    static Status      deserialize(const uint8_t*& p, const uint8_t* end, Value& out);

private:
    ValueKind    kind_ = ValueKind::Int;
    int32_t      int_ = 0;
    double       float_ = 0.0;
    bool         bool_ = false;
    std::string  str_;
};
