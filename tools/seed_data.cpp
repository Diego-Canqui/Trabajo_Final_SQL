#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "execution_engine/storage_adapter.h"
#include "storage_engine/index/BTree.h"
#include "storage_engine/storage/HeapFile.h"
#include "storage_engine/storage/PageManager.h"
#include "storage_engine/storage/Tuple.h"
#include "storage_engine/storage/Value.h"

namespace {

void removeIfExists(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void buildIndex(const std::string& idxPath,
                const std::vector<std::pair<int32_t, RowID>>& entries,
                size_t pageSize) {
    removeIfExists(idxPath);
    PageManager idxPm;
    if (PageManager::open(idxPath, pageSize, idxPm) != Status::Ok) {
        throw std::runtime_error("No se pudo crear archivo de indice: " + idxPath);
    }
    BTree tree;
    if (BTree::open(idxPm, tree) != Status::Ok) {
        throw std::runtime_error("No se pudo inicializar BTree: " + idxPath);
    }
    if (tree.bulkLoad(entries) != Status::Ok) {
        throw std::runtime_error("Fallo bulkLoad de BTree: " + idxPath);
    }
    idxPm.flush();
}

void seedEmpleados(const std::string& dataDir, int count, size_t pageSize) {
    const std::string tblPath = (std::filesystem::path(dataDir) / "empleados.tbl").string();
    const std::string idxPath = engine::StorageAdapter::indexPathFor(tblPath);
    removeIfExists(tblPath);

    PageManager pm;
    if (PageManager::open(tblPath, pageSize, pm) != Status::Ok) {
        throw std::runtime_error("No se pudo crear " + tblPath);
    }
    HeapFile heap(pm);

    static const char* kNombres[] = {
        "Ana", "Bruno", "Carla", "Diego", "Elena",
        "Fabian", "Gabriela", "Hugo", "Irene", "Jorge"
    };
    static const char* kApellidos[] = {
        "Quispe", "Mamani", "Flores", "Rojas", "Mendoza",
        "Vargas", "Paredes", "Salazar", "Castro", "Torres"
    };

    std::vector<std::pair<int32_t, RowID>> pkEntries;
    pkEntries.reserve(static_cast<size_t>(count));

    for (int32_t id = 1; id <= count; ++id) {
        std::string nombre = std::string(kNombres[(id - 1) % 10]) + "_" +
                             kApellidos[((id - 1) / 10) % 10] + "_" +
                             std::to_string(id);
        int32_t edad = 20 + ((id * 7) % 45);                              // 20..64
        double salario = 1800.0 + static_cast<double>((id * 137) % 6200) +
                         ((id % 4) * 0.25);                               // 1800.00..7999.75
        bool activo = (id % 5 != 0);                                      // 80% activos
        int32_t departamentoId = 1 + ((id - 1) % count);                  // 1..count

        Tuple t;
        t.append(Value(id));
        t.append(Value(std::move(nombre)));
        t.append(Value(edad));
        t.append(Value(salario));
        t.append(Value(activo));
        t.append(Value(departamentoId));

        RowID rid{};
        if (heap.insert(t, rid) != Status::Ok) {
            throw std::runtime_error("Error insertando tupla en empleados");
        }
        pkEntries.emplace_back(id, rid);
    }
    heap.flush();
    buildIndex(idxPath, pkEntries, pageSize);

    std::cout << "[seed_data] empleados: " << heap.recordCount()
              << " registros -> " << tblPath << " + " << idxPath << "\n";
}

void seedDepartamentos(const std::string& dataDir, int count, size_t pageSize) {
    const std::string tblPath = (std::filesystem::path(dataDir) / "departamentos.tbl").string();
    const std::string idxPath = engine::StorageAdapter::indexPathFor(tblPath);
    removeIfExists(tblPath);

    PageManager pm;
    if (PageManager::open(tblPath, pageSize, pm) != Status::Ok) {
        throw std::runtime_error("No se pudo crear " + tblPath);
    }
    HeapFile heap(pm);

    static const char* kAreas[] = {
        "Ingenieria", "Finanzas", "Operaciones", "Marketing", "Datos",
        "Seguridad", "Producto", "Soporte", "Investigacion", "Legal"
    };

    std::vector<std::pair<int32_t, RowID>> pkEntries;
    pkEntries.reserve(static_cast<size_t>(count));

    for (int32_t id = 1; id <= count; ++id) {
        std::string nombre = std::string(kAreas[(id - 1) % 10]) + "_" + std::to_string(id);
        double presupuesto = 25000.0 + static_cast<double>((id * 911) % 275000) +
                             ((id % 2) * 0.5);                            // 25000.0..299999.5
        bool activo = (id % 7 != 0);

        Tuple t;
        t.append(Value(id));
        t.append(Value(std::move(nombre)));
        t.append(Value(presupuesto));
        t.append(Value(activo));

        RowID rid{};
        if (heap.insert(t, rid) != Status::Ok) {
            throw std::runtime_error("Error insertando tupla en departamentos");
        }
        pkEntries.emplace_back(id, rid);
    }
    heap.flush();
    buildIndex(idxPath, pkEntries, pageSize);

    std::cout << "[seed_data] departamentos: " << heap.recordCount()
              << " registros -> " << tblPath << " + " << idxPath << "\n";
}

void seedProyectos(const std::string& dataDir, int count, size_t pageSize) {
    const std::string tblPath = (std::filesystem::path(dataDir) / "proyectos.tbl").string();
    const std::string idxPath = engine::StorageAdapter::indexPathFor(tblPath);
    removeIfExists(tblPath);

    PageManager pm;
    if (PageManager::open(tblPath, pageSize, pm) != Status::Ok) {
        throw std::runtime_error("No se pudo crear " + tblPath);
    }
    HeapFile heap(pm);

    static const char* kTemas[] = {
        "MotorSQL", "Analitica", "CloudSync", "Pagos", "Telemetry",
        "Indexador", "Backup", "PortalWeb", "MobileApp", "Auditoria"
    };

    std::vector<std::pair<int32_t, RowID>> pkEntries;
    pkEntries.reserve(static_cast<size_t>(count));

    for (int32_t codigo = 1; codigo <= count; ++codigo) {
        std::string titulo = std::string(kTemas[(codigo - 1) % 10]) + "_" + std::to_string(codigo);
        int32_t horasEstimadas = 40 + ((codigo * 23) % 960);              // 40..999
        double costo = 5000.0 + static_cast<double>((codigo * 419) % 95000) +
                       ((codigo % 4) * 0.25);                             // 5000.0..99999.75
        bool finalizado = (codigo % 3 == 0);

        Tuple t;
        t.append(Value(codigo));
        t.append(Value(std::move(titulo)));
        t.append(Value(horasEstimadas));
        t.append(Value(costo));
        t.append(Value(finalizado));

        RowID rid{};
        if (heap.insert(t, rid) != Status::Ok) {
            throw std::runtime_error("Error insertando tupla en proyectos");
        }
        pkEntries.emplace_back(codigo, rid);
    }
    heap.flush();
    buildIndex(idxPath, pkEntries, pageSize);

    std::cout << "[seed_data] proyectos: " << heap.recordCount()
              << " registros -> " << tblPath << " + " << idxPath << "\n";
}

} // namespace

int main(int argc, char* argv[]) {
    int rowsPerTable = 1200;
    std::string dataDir = "data";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--rows" && i + 1 < argc) {
            rowsPerTable = std::atoi(argv[++i]);
        } else if (arg == "--data-dir" && i + 1 < argc) {
            dataDir = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Uso: " << argv[0] << " [--rows N] [--data-dir ruta]\n";
            return 0;
        }
    }

    if (rowsPerTable < 1000) {
        std::cerr << "Advertencia: se recomienda >= 1000 registros por tabla (actual: "
                  << rowsPerTable << ").\n";
    }

    try {
        std::filesystem::create_directories(dataDir);
        seedEmpleados(dataDir, rowsPerTable, engine::kDefaultPageSize);
        seedDepartamentos(dataDir, rowsPerTable, engine::kDefaultPageSize);
        seedProyectos(dataDir, rowsPerTable, engine::kDefaultPageSize);
        std::cout << "[seed_data] Poblacion completada exitosamente.\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[seed_data] Error: " << ex.what() << "\n";
        return 1;
    }
}
