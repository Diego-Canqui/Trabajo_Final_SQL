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

void testDDL_DML_PersistenceAndConcurrency(const std::string& schemaPath) {
    std::cout << "\n[Suite] DDL, DML, Persistencia en Disco, PK Unica y Concurrencia Escritura/Lectura\n";

    {
        engine::QueryExecutor exec(schemaPath);

        // 1. SHOW TABLES en base default
        auto rShowDef = exec.executeSQL("SHOW TABLES;");
        check(rShowDef.ok && rShowDef.rows.size() == 3,
              "SHOW TABLES en base default lista 3 tablas");

        // 2. CREATE DATABASE + SHOW DATABASES + USE
        auto rCdb = exec.executeSQL("CREATE DATABASE tienda;");
        check(rCdb.ok && rCdb.rows.size() == 1,
              "CREATE DATABASE tienda exitoso");

        auto rCdbDup = exec.executeSQL("CREATE DATABASE tienda;");
        check(!rCdbDup.ok && rCdbDup.errorStage == "SEMANTIC",
              "CREATE DATABASE duplicado rechazado");

        auto rShowDbs = exec.executeSQL("SHOW DATABASES;");
        check(rShowDbs.ok && rShowDbs.rows.size() == 2,
              "SHOW DATABASES lista default y tienda");

        auto rUse = exec.executeSQL("USE tienda;");
        check(rUse.ok && exec.activeDatabaseName() == "tienda",
              "USE tienda cambia base de datos activa");

        auto rShowEmpty = exec.executeSQL("SHOW TABLES;");
        check(rShowEmpty.ok && rShowEmpty.rows.empty(),
              "SHOW TABLES en BD nueva devuelve 0 tablas");

        // 3. CREATE TABLE con PK INT (crea .tbl + .idx con raiz B+ vacia)
        auto rCt = exec.executeSQL(
            "CREATE TABLE productos (id INT PRIMARY KEY, nombre VARCHAR(50), precio FLOAT, disponible BOOL);");
        check(rCt.ok && rCt.rows.size() == 1 && rCt.rows[0][4] == "SI (.idx)",
              "CREATE TABLE productos crea tabla e indice B+");

        // 4. INSERT posicional y con columnas nombradas + coercion INT -> FLOAT
        auto rIns1 = exec.executeSQL(
            "INSERT INTO productos VALUES (1, 'Teclado', 149.90, true);");
        check(rIns1.ok && rIns1.rows.size() == 1 && rIns1.rows[0][5] == "1",
              "INSERT posicional inserta tupla e indexa PK=1");

        auto rIns2 = exec.executeSQL(
            "INSERT INTO productos (nombre, id, disponible, precio) VALUES ('Mouse', 2, false, 75);");
        check(rIns2.ok && rIns2.rows.size() == 1 && rIns2.rows[0][5] == "2",
              "INSERT con columnas reordenadas y coercion INT->FLOAT funciona");

        // 5. Rechazo de clave primaria duplicada
        auto rDupPk = exec.executeSQL(
            "INSERT INTO productos VALUES (1, 'Duplicado', 10.0, true);");
        check(!rDupPk.ok && rDupPk.errorStage == "EXECUTION" &&
                  rDupPk.errorMessage.find("duplicada") != std::string::npos,
              "INSERT con PK duplicada es rechazado consultando el BTree");

        // 6. SELECT con IndexScan y WHERE booleano
        auto rSelPk = exec.executeSQL("SELECT nombre, precio FROM productos WHERE id = 2;");
        check(rSelPk.ok && rSelPk.rows.size() == 1 && rSelPk.rows[0][0] == "Mouse",
              "SELECT por PK recién insertada funciona via BTree IndexScan");

        auto rSelBool = exec.executeSQL("SELECT id, nombre FROM productos WHERE disponible = true;");
        check(rSelBool.ok && rSelBool.rows.size() == 1 && rSelBool.rows[0][1] == "Teclado",
              "SELECT con literal booleano WHERE disponible = true funciona");

        // 7. Concurrencia de INSERTs y SELECTs simultaneos sobre la misma tabla
        constexpr int kWriters = 4;
        constexpr int kInsertsPerWriter = 15;
        constexpr int kReaders = 4;
        std::atomic<int> rwFailures{0};
        std::vector<std::thread> threads;

        for (int w = 0; w < kWriters; ++w) {
            threads.emplace_back([&, w]() {
                for (int i = 0; i < kInsertsPerWriter; ++i) {
                    int id = 100 + w * 100 + i;
                    auto r = exec.executeSQL(
                        "INSERT INTO productos VALUES (" + std::to_string(id) +
                        ", 'Prod_" + std::to_string(id) + "', 19.5, true);");
                    if (!r.ok) {
                        rwFailures.fetch_add(1);
                    }
                }
            });
        }
        for (int rd = 0; rd < kReaders; ++rd) {
            threads.emplace_back([&]() {
                for (int i = 0; i < 20; ++i) {
                    auto r = exec.executeSQL("SELECT id FROM productos;");
                    if (!r.ok || r.rows.size() < 2) {
                        rwFailures.fetch_add(1);
                    }
                }
            });
        }
        for (auto& th : threads) th.join();

        auto rCount = exec.executeSQL("SELECT id FROM productos;");
        const size_t expectedRows = 2 + static_cast<size_t>(kWriters * kInsertsPerWriter);
        check(rwFailures.load() == 0 && rCount.ok && rCount.rows.size() == expectedRows,
              "4 escritores + 4 lectores concurrentes sobre la misma tabla sin corrupcion",
              "fallos=" + std::to_string(rwFailures.load()) +
                  ", filas=" + std::to_string(rCount.rows.size()));
    }

    // 8. Persistencia real tras reiniciar el motor (nueva instancia de QueryExecutor)
    {
        engine::QueryExecutor restarted(schemaPath);

        auto rDbs = restarted.executeSQL("SHOW DATABASES;");
        check(rDbs.ok && rDbs.rows.size() == 2,
              "Persistencia tras reinicio: base de datos 'tienda' sigue registrada");

        auto rUse = restarted.executeSQL("USE tienda;");
        check(rUse.ok, "Persistencia tras reinicio: USE tienda exitoso");

        auto rTables = restarted.executeSQL("SHOW TABLES;");
        check(rTables.ok && rTables.rows.size() == 1 && rTables.rows[0][1] == "productos" &&
                  rTables.rows[0][3] == "62",
              "Persistencia tras reinicio: tabla 'productos' con 62 filas en disco");

        auto rLookup = restarted.executeSQL("SELECT id, nombre FROM productos WHERE id = 205;");
        check(rLookup.ok && rLookup.rows.size() == 1 && rLookup.rows[0][1] == "Prod_205",
              "Persistencia tras reinicio: busqueda por BTree encuentra fila insertada previamente");
    }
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
    testDDL_DML_PersistenceAndConcurrency(schemaPath);

    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    std::cout << "\n========================================\n"
              << "Resumen test_execution: " << gPassed << " pasaron, " << gFailed << " fallaron.\n"
              << "========================================\n";
    return gFailed == 0 ? 0 : 1;
}
