#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "semantic_analyzer/catalog.h"
#include "storage_engine/common/Types.h"
#include "storage_engine/storage/HeapFile.h"
#include "storage_engine/storage/PageManager.h"
#include "storage_engine/storage/Tuple.h"

namespace engine {

constexpr size_t kDefaultPageSize = 4096;

// Cursor de lectura secuencial (SeqScan) independiente por consulta/hilo.
// Mantiene su propio PageManager/HeapFile/Scan y un shared_lock sobre la tabla,
// garantizando concurrencia sin data races en seekg/read ni contadores compartidos.
class TableScanner {
public:
    TableScanner(std::shared_lock<std::shared_mutex> lock,
                 std::unique_ptr<PageManager> pm);

    bool next(Tuple& outTuple, RowID& outRid);
    bool next(Tuple& outTuple);
    void reset();

private:
    std::shared_lock<std::shared_mutex> lock_;
    std::unique_ptr<PageManager> pm_;
    HeapFile heap_;
    HeapFile::Scan scan_;
};

// Adaptador thread-safe entre el CatalogManager y los archivos de Fase 1 (HeapFile + BTree).
class StorageAdapter {
public:
    explicit StorageAdapter(const semantic::CatalogManager& catalog,
                            std::string baseDir = "",
                            size_t pageSize = kDefaultPageSize);

    // Abre un cursor SeqScan independiente y thread-safe para la tabla indicada.
    std::unique_ptr<TableScanner> openScan(const std::string& tableName) const;

    // Verifica si existe archivo de indice B+ (.idx) para la tabla.
    bool hasPrimaryKeyIndex(const std::string& tableName) const;

    // Ejecuta una busqueda exacta por llave primaria INT usando el BTree de Fase 1.
    // Devuelve true si pudo usar el indice (outTuples puede quedar vacio si no hay match).
    bool indexScanByPrimaryKey(const std::string& tableName,
                               int32_t key,
                               std::vector<Tuple>& outTuples) const;

    // Inserta una tupla en disco (HeapFile + BTree si tiene PK INT) bajo bloqueo exclusivo por tabla.
    // Rechaza claves primarias duplicadas consultando el BTree antes de escribir.
    RowID insertTuple(const std::string& tableName,
                      const Tuple& tuple,
                      bool hasIntPrimaryKey,
                      int32_t primaryKeyValue) const;

    // Crea e inicializa en disco los archivos .tbl (HeapFile) y opcionalmente .idx (BTree con raiz vacia).
    void createTableStorage(const std::string& tablePath,
                            bool createPrimaryKeyIndex) const;

    // Devuelve la cantidad de registros persistidos en el HeapFile de la tabla.
    size_t tableRecordCount(const std::string& tableName) const;

    // Resuelve la ruta fisica al archivo .tbl de una tabla del catalogo.
    std::string resolveTablePath(const std::string& tableName) const;

    // Deriva la ruta del archivo de indice .idx a partir de la ruta .tbl.
    static std::string indexPathFor(const std::string& tablePath);

private:
    std::shared_mutex& mutexForTable(const std::string& tableKey) const;
    std::string resolveExistingPath(const std::string& rawPath) const;

    const semantic::CatalogManager& catalog_;
    std::string baseDir_;
    size_t pageSize_;

    mutable std::mutex mutexMapGuard_;
    mutable std::unordered_map<std::string, std::unique_ptr<std::shared_mutex>> tableMutexes_;
};

} // namespace engine
