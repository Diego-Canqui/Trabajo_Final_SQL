#pragma once

#include "../execution_engine/engine_interface.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <string>

namespace network {

// Motor simulado thread-safe para desarrollar y probar la capa TCP
// independientemente del motor en disco.
class MockQueryEngine final : public engine::IQueryEngine {
public:
    engine::QueryResult executeSQL(const std::string& sql) const override {
        const auto start = std::chrono::steady_clock::now();
        engine::QueryResult res;

        std::string trimmed = trim(sql);
        std::string upper = toUpper(trimmed);

        auto finish = [&](engine::QueryResult r) {
            const auto end = std::chrono::steady_clock::now();
            r.elapsedMs = std::chrono::duration<double, std::milli>(end - start).count();
            return r;
        };

        if (trimmed.empty() || trimmed == ";") {
            res.ok = false;
            res.errorStage = "LEXER";
            res.errorMessage = "Consulta SQL vacia.";
            return finish(res);
        }

        if (upper.find('@') != std::string::npos) {
            res.ok = false;
            res.errorStage = "LEXER";
            res.errorMessage = "Caracter ilegal '@' en la consulta.";
            return finish(res);
        }

        if (upper.rfind("SELECT", 0) != 0) {
            res.ok = false;
            res.errorStage = "PARSER";
            res.errorMessage = "Se esperaba la palabra clave SELECT.";
            return finish(res);
        }

        if (upper.find("NO_EXISTE") != std::string::npos) {
            res.ok = false;
            res.errorStage = "SEMANTIC";
            res.errorMessage = "Tabla o columna 'NO_EXISTE' no existe en el catalogo.";
            return finish(res);
        }

        if (upper.find("EMPTY") != std::string::npos ||
            upper.find("ID = -1") != std::string::npos ||
            upper.find("ID=-1") != std::string::npos) {
            res.ok = true;
            res.columns = {"id", "nombre", "salario", "activo"};
            res.rows = {};
            return finish(res);
        }

        if (upper.find("DEPARTAMENTOS") != std::string::npos) {
            res.ok = true;
            res.columns = {"id", "nombre", "presupuesto", "activo"};
            res.rows = {
                {"1", "Ingenieria", "250000.50", "true"},
                {"2", "Datos", "180000.00", "true"},
                {"3", "Soporte", "95000.75", "false"}
            };
            return finish(res);
        }

        if (upper.find("PROYECTOS") != std::string::npos) {
            res.ok = true;
            res.columns = {"codigo", "titulo", "horas_estimadas", "costo", "finalizado"};
            res.rows = {
                {"101", "Motor SQL", "120", "15000.00", "false"},
                {"102", "Indice B+", "80", "9200.50", "true"}
            };
            return finish(res);
        }

        res.ok = true;
        res.columns = {"id", "nombre", "edad", "salario", "activo", "departamento_id"};
        res.rows = {
            {"1", "Ana Perez", "29", "4500.50", "true", "1"},
            {"2", "Luis Gomez", "34", "5200.00", "true", "2"},
            {"3", "Carla Ruiz", "41", "6100.75", "false", "1"}
        };
        return finish(res);
    }

private:
    static std::string trim(const std::string& s) {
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

    static std::string toUpper(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        return s;
    }
};

} // namespace network
