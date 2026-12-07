#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "execution_engine/query_executor.h"
#include "storage_engine/index/BTree.h"
#include "storage_engine/storage/HeapFile.h"
#include "storage_engine/storage/PageManager.h"
#include "storage_engine/storage/Tuple.h"
#include "storage_engine/storage/Value.h"

namespace {

int gPassed = 0;
int gFailed = 0;

void check(bool cond, const std::string& name, const std::string& detail = "") {
    if (cond) {
        ++gPassed;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++gFailed;
        std::cerr << "  [FAIL] " << name;
        if (!detail.empty()) std::cerr << " -> " << detail;
        std::cerr << "\n";
    }
}

void testValueFloatAndBool() {
    std::cout << "\n[Suite] Value FLOAT y BOOLEAN\n";

    // FLOAT round-trip
    const double floats[] = {0.0, -0.0, 1.5, -42.75, 123456.789, 1e-6};
    bool floatOk = true;
    for (double d : floats) {
        std::vector<uint8_t> buf;
        Value v(d);
        v.serializeTo(buf);
        if (buf.size() != 11 || v.serializedSize() != 11 || buf[0] != 2) {
            floatOk = false;
            break;
        }
        const uint8_t* p = buf.data();
        Value out(0);
        if (Value::deserialize(p, buf.data() + buf.size(), out) != Status::Ok ||
            out.kind() != ValueKind::Float ||
            std::fabs(out.asFloat() - d) > 1e-12 ||
            p != buf.data() + buf.size()) {
            floatOk = false;
            break;
        }
    }
    check(floatOk, "Value(double) round-trip y formato little-endian (11 B)");

    // BOOLEAN round-trip
    bool boolOk = true;
    for (bool b : {false, true}) {
        std::vector<uint8_t> buf;
        Value v(b);
        v.serializeTo(buf);
        if (buf.size() != 4 || v.serializedSize() != 4 || buf[0] != 3) {
            boolOk = false;
            break;
        }
        const uint8_t* p = buf.data();
        Value out(0);
        if (Value::deserialize(p, buf.data() + buf.size(), out) != Status::Ok ||
            out.kind() != ValueKind::Bool ||
            out.asBool() != b ||
            p != buf.data() + buf.size()) {
            boolOk = false;
            break;
        }
    }
    check(boolOk, "Value(bool) round-trip y formato (4 B)");

    // Corrupcion: FLOAT len != 8 y BOOL valor > 1
    {
        std::vector<uint8_t> badFloat = {2, 4, 0, 1, 2, 3, 4};
        const uint8_t* p = badFloat.data();
        Value out(0);
        check(Value::deserialize(p, badFloat.data() + badFloat.size(), out) == Status::Corrupt,
              "FLOAT con len != 8 devuelve Status::Corrupt");
    }
    {
        std::vector<uint8_t> badBool = {3, 1, 0, 2};
        const uint8_t* p = badBool.data();
        Value out(0);
        check(Value::deserialize(p, badBool.data() + badBool.size(), out) == Status::Corrupt,
              "BOOLEAN con byte > 1 devuelve Status::Corrupt");
    }
}

void buildTestDataset(const std::string& dir, const std::string& schemaPath, int rows) {
    std::filesystem::create_directories(dir);

    // Escribir schema.csv temporal apuntando al directorio de prueba
    std::ofstream schema(schemaPath);
    schema << "table,storage_path,column,position,type,pk,nullable\n"
           << "empleados," << dir << "/empleados.tbl,id,1,INT,true,false\n"
           << "empleados," << dir << "/empleados.tbl,nombre,2,VARCHAR,false,false\n"
           << "empleados," << dir << "/empleados.tbl,edad,3,INT,false,true\n"
           << "empleados," << dir << "/empleados.tbl,salario,4,FLOAT,false,false\n"
           << "empleados," << dir << "/empleados.tbl,activo,5,BOOLEAN,false,false\n"
           << "empleados," << dir << "/empleados.tbl,departamento_id,6,INT,false,true\n"
           << "departamentos," << dir << "/departamentos.tbl,id,1,INT,true,false\n"
           << "departamentos," << dir << "/departamentos.tbl,nombre,2,VARCHAR,false,false\n"
           << "departamentos," << dir << "/departamentos.tbl,presupuesto,3,FLOAT,false,false\n"
           << "departamentos," << dir << "/departamentos.tbl,activo,4,BOOLEAN,false,false\n"
           << "proyectos," << dir << "/proyectos.tbl,codigo,1,INT,true,false\n"
           << "proyectos," << dir << "/proyectos.tbl,titulo,2,VARCHAR,false,false\n"
           << "proyectos," << dir << "/proyectos.tbl,horas_estimadas,3,INT,false,true\n"
           << "proyectos," << dir << "/proyectos.tbl,costo,4,FLOAT,false,false\n"
           << "proyectos," << dir << "/proyectos.tbl,finalizado,5,BOOLEAN,false,false\n";
    schema.close();

    auto writeTable = [&](const std::string& name, auto makeTuple) {
        const std::string tbl = dir + "/" + name + ".tbl";
        const std::string idx = dir + "/" + name + ".idx";
        std::error_code ec;
        std::filesystem::remove(tbl, ec);
        std::filesystem::remove(idx, ec);

        PageManager pm;
        PageManager::open(tbl, engine::kDefaultPageSize, pm);
        HeapFile heap(pm);

        std::vector<std::pair<int32_t, RowID>> entries;
        entries.reserve(static_cast<size_t>(rows));
        for (int32_t id = 1; id <= rows; ++id) {
            Tuple t = makeTuple(id);
            RowID rid{};
            heap.insert(t, rid);
            entries.emplace_back(id, rid);
        }
        heap.flush();

        PageManager idxPm;
        PageManager::open(idx, engine::kDefaultPageSize, idxPm);
        BTree tree;
        BTree::open(idxPm, tree);
        tree.bulkLoad(entries);
        idxPm.flush();
    };

    writeTable("empleados", [](int32_t id) {
        Tuple t;
        t.append(Value(id));
        t.append(Value(std::string("Emp_") + std::to_string(id)));
        t.append(Value(20 + (id % 40)));                       // edad: 20..59
        t.append(Value(2000.0 + static_cast<double>(id) * 5.5)); // salario: 2005.5 ..
        t.append(Value(id % 2 == 0));
        t.append(Value(1 + (id % 10)));
        return t;
    });

    writeTable("departamentos", [](int32_t id) {
        Tuple t;
        t.append(Value(id));
        t.append(Value(std::string("Dept_") + std::to_string(id)));
        t.append(Value(50000.0 + static_cast<double>(id) * 100.25));
        t.append(Value(id % 3 != 0));
        return t;
    });

    writeTable("proyectos", [](int32_t id) {
        Tuple t;
        t.append(Value(id));
        t.append(Value(std::string("Proj_") + std::to_string(id)));
        t.append(Value(100 + id));
        t.append(Value(10000.0 + static_cast<double>(id) * 25.0));
        t.append(Value(id % 4 == 0));
        return t;
    });
}

void testQueryExecution(const engine::QueryExecutor& exec, int totalRows) {
    std::cout << "\n[Suite] Motor de Ejecucion SQL (SeqScan, IndexScan, WHERE, Errores)\n";

    // 1. SELECT * en las 3 tablas
    {
        auto r1 = exec.executeSQL("SELECT * FROM empleados;");
        check(r1.ok && r1.columns.size() == 6 && static_cast<int>(r1.rows.size()) == totalRows,
              "SELECT * FROM empleados devuelve todas las filas y 6 columnas");

        auto r2 = exec.executeSQL("SELECT * FROM departamentos;");
        check(r2.ok && r2.columns.size() == 4 && static_cast<int>(r2.rows.size()) == totalRows,
              "SELECT * FROM departamentos devuelve todas las filas y 4 columnas");

        auto r3 = exec.executeSQL("SELECT * FROM proyectos;");
        check(r3.ok && r3.columns.size() == 5 && static_cast<int>(r3.rows.size()) == totalRows,
              "SELECT * FROM proyectos devuelve todas las filas y 5 columnas");
    }

    // 2. Proyeccion parcial
    {
        auto r = exec.executeSQL("SELECT nombre, salario FROM empleados WHERE id <= 5;");
        check(r.ok && r.columns.size() == 2 && r.columns[0] == "nombre" && r.columns[1] == "salario" &&
                  r.rows.size() == 5 && r.rows[0][0] == "Emp_1",
              "Proyeccion parcial SELECT nombre, salario WHERE id <= 5");
    }

    // 3. IndexScan por llave primaria INT (B+ Tree)
    {
        auto r = exec.executeSQL("SELECT id, nombre, salario FROM empleados WHERE id = 500;");
        check(r.ok && r.rows.size() == 1 && r.rows[0][0] == "500" && r.rows[0][1] == "Emp_500",
              "IndexScan B+ Tree en WHERE id = 500");

        auto rProj = exec.executeSQL("SELECT codigo, titulo FROM proyectos WHERE codigo = 999;");
        check(rProj.ok && rProj.rows.size() == 1 && rProj.rows[0][0] == "999" &&
                  rProj.rows[0][1] == "Proj_999",
              "IndexScan B+ Tree en WHERE codigo = 999");
    }

    // 4. Operadores relacionales (<>, !=, <, >, <=, >=) + VARCHAR
    {
        auto rEq = exec.executeSQL("SELECT id FROM empleados WHERE nombre = 'Emp_42';");
        check(rEq.ok && rEq.rows.size() == 1 && rEq.rows[0][0] == "42",
              "Comparacion exacta VARCHAR (nombre = 'Emp_42')");

        auto rNeq = exec.executeSQL("SELECT id FROM empleados WHERE id <= 10 AND id <> 5;");
        check(rNeq.ok && rNeq.rows.size() == 9,
              "Operador <> con AND (id <= 10 AND id <> 5 -> 9 filas)");

        auto rBangNeq = exec.executeSQL("SELECT id FROM empleados WHERE id <= 10 AND id != 5;");
        check(rBangNeq.ok && rBangNeq.rows.size() == 9,
              "Operador != con AND (id <= 10 AND id != 5 -> 9 filas)");
    }

    // 5. Operadores logicos compuestos (AND / OR)
    {
        auto r = exec.executeSQL("SELECT id FROM empleados WHERE id = 10 OR id = 20 OR id = 30;");
        check(r.ok && r.rows.size() == 3,
              "WHERE compuesto con multiples OR devuelve 3 filas exactas");
    }

    // 6. Aritmetica y promocion numerica INT -> FLOAT
    {
        // id = 1..1000, salario = 2000.0 + id * 5.5
        // salario > 7000 (FLOAT vs INT literal -> promocion INT -> FLOAT)
        // 2000 + 5.5*id > 7000 => 5.5*id > 5000 => id >= 910 => 1000 - 910 + 1 = 91 filas
        auto rPromo = exec.executeSQL("SELECT id, salario FROM empleados WHERE salario > 7000;");
        check(rPromo.ok && rPromo.rows.size() == 91,
              "Promocion numerica INT -> FLOAT (salario > 7000 -> 91 filas)",
              "obtenidas=" + std::to_string(rPromo.rows.size()));

        // Expresion aritmetica en postorden: id = 2 * 10 + 10 => id = 30
        auto rArith = exec.executeSQL("SELECT id FROM empleados WHERE id = 2 * 10 + 10;");
        check(rArith.ok && rArith.rows.size() == 1 && rArith.rows[0][0] == "30",
              "Evaluacion aritmetica en postorden (id = 2 * 10 + 10 -> id 30)");

        // Promocion INT -> FLOAT en aritmetica: salario > 6500.0 + 500 => salario > 7000.0 => 91 filas
        auto rArithPromo = exec.executeSQL("SELECT id FROM empleados WHERE salario > 6500.0 + 500;");
        check(rArithPromo.ok && rArithPromo.rows.size() == 91,
              "Promocion INT -> FLOAT en aritmetica (salario > 6500.0 + 500 -> 91 filas)",
              "obtenidas=" + std::to_string(rArithPromo.rows.size()));
    }

    // 7. Consulta valida con 0 filas (no es error)
    {
        auto rZero = exec.executeSQL("SELECT id, nombre FROM empleados WHERE id = 999999;");
        check(rZero.ok && rZero.errorStage.empty() && rZero.columns.size() == 2 && rZero.rows.empty(),
              "Consulta valida con 0 filas retorna ok=true y 0 filas (IndexScan)");

        auto rZeroSeq = exec.executeSQL("SELECT id FROM empleados WHERE edad > 200;");
        check(rZeroSeq.ok && rZeroSeq.errorStage.empty() && rZeroSeq.columns.size() == 1 && rZeroSeq.rows.empty(),
              "Consulta valida con 0 filas retorna ok=true y 0 filas (SeqScan)");
    }

    // 8. Manejo de errores por etapa (LEXER, PARSER, SEMANTIC, EXECUTION)
    {
        auto rLex = exec.executeSQL("SELECT @ FROM empleados;");
        check(!rLex.ok && rLex.errorStage == "LEXER",
              "Error lexico reporta errorStage == LEXER");

        auto rParse = exec.executeSQL("SELECT id empleados;");
        check(!rParse.ok && rParse.errorStage == "PARSER",
              "Error sintactico reporta errorStage == PARSER");

        auto rSemTable = exec.executeSQL("SELECT id FROM tabla_inexistente;");
        check(!rSemTable.ok && rSemTable.errorStage == "SEMANTIC",
              "Error semantico (tabla inexistente) reporta errorStage == SEMANTIC");

        auto rSemType = exec.executeSQL("SELECT id FROM empleados WHERE edad = 'texto';");
        check(!rSemType.ok && rSemType.errorStage == "SEMANTIC",
              "Error semantico (tipo incompatible) reporta errorStage == SEMANTIC");

        auto rExecDiv0 = exec.executeSQL("SELECT id FROM empleados WHERE salario > 100 / 0;");
        check(!rExecDiv0.ok && rExecDiv0.errorStage == "EXECUTION",
              "Error de ejecucion (division por cero) reporta errorStage == EXECUTION");
    }
}

void testMultithreadedSafety(const engine::QueryExecutor& exec, int totalRows) {
    std::cout << "\n[Suite] Concurrencia Multihilo directa sobre QueryExecutor\n";

    constexpr int kThreads = 8;
    constexpr int kIterations = 20;
    std::atomic<int> failures{0};

    std::vector<std::thread> workers;
    workers.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t]() {
            for (int iter = 0; iter < kIterations; ++iter) {
                const int kind = (t + iter) % 5;
                if (kind == 0) {
                    auto r = exec.executeSQL("SELECT * FROM empleados;");
                    if (!r.ok || static_cast<int>(r.rows.size()) != totalRows) {
                        failures.fetch_add(1);
                    }
                } else if (kind == 1) {
                    const int targetId = 1 + ((t * 97 + iter * 13) % totalRows);
                    auto r = exec.executeSQL("SELECT id, nombre FROM empleados WHERE id = " +
                                             std::to_string(targetId) + ";");
                    if (!r.ok || r.rows.size() != 1 || r.rows[0][0] != std::to_string(targetId)) {
                        failures.fetch_add(1);
                    }
                } else if (kind == 2) {
                    auto r = exec.executeSQL("SELECT id, salario FROM empleados WHERE salario > 7000;");
                    if (!r.ok || r.rows.size() != 91) {
                        failures.fetch_add(1);
                    }
                } else if (kind == 3) {
                    auto r = exec.executeSQL("SELECT codigo, titulo FROM proyectos WHERE codigo > 950;");
                    if (!r.ok || r.rows.size() != 50) {
                        failures.fetch_add(1);
                    }
                } else {
                    auto r = exec.executeSQL("SELECT id FROM no_existe;");
                    if (r.ok || r.errorStage != "SEMANTIC") {
                        failures.fetch_add(1);
                    }
                }
            }
        });
    }

    for (auto& th : workers) {
        th.join();
    }

    check(failures.load() == 0,
          "8 hilos x 20 consultas simultaneas (160 ejecuciones) sin corrupcion ni data races",
          "fallos=" + std::to_string(failures.load()));
}

} // namespace

int main() {
    testValueFloatAndBool();

    const std::string tmpDir = "/tmp/trabajo_final_sql_exec_test";
    const std::string schemaPath = tmpDir + "/schema.csv";
    constexpr int kRows = 1000;

    buildTestDataset(tmpDir, schemaPath, kRows);
    engine::QueryExecutor executor(schemaPath);

    testQueryExecution(executor, kRows);
    testMultithreadedSafety(executor, kRows);

    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    std::cout << "\n========================================\n"
              << "Resumen test_execution: " << gPassed << " pasaron, " << gFailed << " fallaron.\n"
              << "========================================\n";
    return gFailed == 0 ? 0 : 1;
}
