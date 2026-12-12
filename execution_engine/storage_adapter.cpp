#include "execution_engine/storage_adapter.h"

#include <filesystem>
#include <stdexcept>
#include <utility>

#include "semantic_analyzer/semantic_types.h"
#include "storage_engine/index/BTree.h"

namespace engine {

TableScanner::TableScanner(std::shared_lock<std::shared_mutex> lock,
                           std::unique_ptr<PageManager> pm)
    : lock_(std::move(lock)),
      pm_(std::move(pm)),
      heap_(*pm_),
      scan_(heap_.scan()) {}

bool TableScanner::next(Tuple& outTuple, RowID& outRid) {
    return scan_.next(outTuple, outRid);
}

bool TableScanner::next(Tuple& outTuple) {
    RowID rid{};
    return scan_.next(outTuple, rid);
}

void TableScanner::reset() {
    scan_.reset();
}

StorageAdapter::StorageAdapter(const semantic::CatalogManager& catalog,
                               std::string baseDir,
                               size_t pageSize)
    : catalog_(catalog),
      baseDir_(std::move(baseDir)),
      pageSize_(pageSize) {}

std::shared_mutex& StorageAdapter::mutexForTable(const std::string& tableKey) const {
    std::lock_guard<std::mutex> guard(mutexMapGuard_);
    auto it = tableMutexes_.find(tableKey);
    if (it == tableMutexes_.end()) {
        auto inserted = tableMutexes_.emplace(tableKey, std::make_unique<std::shared_mutex>());
        return *inserted.first->second;
    }
    return *it->second;
}

std::string StorageAdapter::resolveExistingPath(const std::string& rawPath) const {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(rawPath, ec) && !ec) {
        return rawPath;
    }
    if (!baseDir_.empty()) {
        fs::path candidate = fs::path(baseDir_) / rawPath;
        if (fs::exists(candidate, ec) && !ec) {
            return candidate.string();
        }
        fs::path fileOnly = fs::path(baseDir_) / fs::path(rawPath).filename();
        if (fs::exists(fileOnly, ec) && !ec) {
            return fileOnly.string();
        }
    }
    return rawPath;
}

std::string StorageAdapter::resolveTablePath(const std::string& tableName) const {
    const semantic::TableMetadata* meta = catalog_.getTable(tableName);
    if (!meta) {
        throw std::runtime_error("Tabla '" + tableName + "' no registrada en el catalogo.");
    }
    return resolveExistingPath(meta->storagePath);
}

std::string StorageAdapter::indexPathFor(const std::string& tablePath) {
    namespace fs = std::filesystem;
    fs::path p(tablePath);
    if (p.extension() == ".tbl") {
        p.replace_extension(".idx");
        return p.string();
    }
    return tablePath + ".idx";
}

std::unique_ptr<TableScanner> StorageAdapter::openScan(const std::string& tableName) const {
    const std::string tableKey = semantic::toLowerAscii(tableName);
    const std::string path = resolveTablePath(tableName);

    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        throw std::runtime_error("Archivo de tabla no encontrado en disco: '" + path + "'.");
    }

    std::shared_lock<std::shared_mutex> lock(mutexForTable(tableKey));

    auto pm = std::make_unique<PageManager>();
    const Status st = PageManager::open(path, pageSize_, *pm);
    if (st != Status::Ok) {
        throw std::runtime_error("Archivo de tabla corrupto o incompatible: '" + path + "'.");
    }

    return std::make_unique<TableScanner>(std::move(lock), std::move(pm));
}

bool StorageAdapter::hasPrimaryKeyIndex(const std::string& tableName) const {
    const semantic::TableMetadata* meta = catalog_.getTable(tableName);
    if (!meta) return false;
    const std::string tablePath = resolveExistingPath(meta->storagePath);
    const std::string idxPath = indexPathFor(tablePath);
    std::error_code ec;
    return std::filesystem::exists(idxPath, ec) && !ec;
}

bool StorageAdapter::indexScanByPrimaryKey(const std::string& tableName,
                                           int32_t key,
                                           std::vector<Tuple>& outTuples) const {
    const std::string tableKey = semantic::toLowerAscii(tableName);
    const std::string tablePath = resolveTablePath(tableName);
    const std::string idxPath = indexPathFor(tablePath);

    std::error_code ec;
    if (!std::filesystem::exists(tablePath, ec) || ec) {
        throw std::runtime_error("Archivo de tabla no encontrado en disco: '" + tablePath + "'.");
    }
    if (!std::filesystem::exists(idxPath, ec) || ec) {
        return false;
    }

    std::shared_lock<std::shared_mutex> lock(mutexForTable(tableKey));

    PageManager heapPm;
    if (PageManager::open(tablePath, pageSize_, heapPm) != Status::Ok) {
        throw std::runtime_error("Archivo de tabla corrupto: '" + tablePath + "'.");
    }

    PageManager idxPm;
    if (PageManager::open(idxPath, pageSize_, idxPm) != Status::Ok) {
        return false;
    }

    BTree tree;
    if (BTree::open(idxPm, tree) != Status::Ok) {
        return false;
    }

    HeapFile heap(heapPm);
    outTuples = tree.indexScan(key, heap);
    return true;
}

RowID StorageAdapter::insertTuple(const std::string& tableName,
                                  const Tuple& tuple,
                                  bool hasIntPrimaryKey,
                                  int32_t primaryKeyValue) const {
    const std::string tableKey = semantic::toLowerAscii(tableName);
    const std::string tablePath = resolveTablePath(tableName);
    const std::string idxPath = indexPathFor(tablePath);

    std::error_code ec;
    if (!std::filesystem::exists(tablePath, ec) || ec) {
        throw std::runtime_error("Archivo de tabla no encontrado en disco: '" + tablePath + "'.");
    }

    // Bloqueo exclusivo por tabla: bloquea lectores y otros escritores en esta tabla,
    // sin afectar operaciones concurrentes sobre otras tablas.
    std::unique_lock<std::shared_mutex> lock(mutexForTable(tableKey));

    PageManager heapPm;
    if (PageManager::open(tablePath, pageSize_, heapPm) != Status::Ok) {
        throw std::runtime_error("Archivo de tabla corrupto o incompatible: '" + tablePath + "'.");
    }

    PageManager idxPm;
    BTree tree;
    bool useIndex = false;
    if (hasIntPrimaryKey) {
        if (PageManager::open(idxPath, pageSize_, idxPm) != Status::Ok) {
            throw std::runtime_error("No se pudo abrir el archivo de indice B+: '" + idxPath + "'.");
        }
        if (BTree::open(idxPm, tree) != Status::Ok) {
            throw std::runtime_error("Indice B+ corrupto: '" + idxPath + "'.");
        }
        useIndex = true;

        // Validar unicidad de PRIMARY KEY antes de escribir en HeapFile
        if (!tree.search(primaryKeyValue).empty()) {
            throw std::runtime_error(
                "Clave primaria duplicada: ya existe un registro con PK = " +
                std::to_string(primaryKeyValue) + " en la tabla '" + tableName + "'.");
        }
    }

    HeapFile heap(heapPm);
    RowID rid{};
    const Status insSt = heap.insert(tuple, rid);
    if (insSt != Status::Ok) {
        throw std::runtime_error("Error al insertar tupla en HeapFile de '" + tableName + "'.");
    }
    heap.flush();

    if (useIndex) {
        const Status idxSt = tree.insert(primaryKeyValue, rid);
        if (idxSt != Status::Ok) {
            throw std::runtime_error("Error al actualizar indice B+ de '" + tableName + "'.");
        }
        idxPm.flush();
    }

    return rid;
}

void StorageAdapter::createTableStorage(const std::string& tablePath,
                                        bool createPrimaryKeyIndex) const {
    namespace fs = std::filesystem;
    fs::path p(tablePath);
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }

    PageManager heapPm;
    if (PageManager::open(tablePath, pageSize_, heapPm) != Status::Ok) {
        throw std::runtime_error("No se pudo crear archivo de tabla en disco: '" + tablePath + "'.");
    }
    HeapFile heap(heapPm);
    heap.flush();

    if (createPrimaryKeyIndex) {
        const std::string idxPath = indexPathFor(tablePath);
        PageManager idxPm;
        if (PageManager::open(idxPath, pageSize_, idxPm) != Status::Ok) {
            throw std::runtime_error("No se pudo crear archivo de indice B+: '" + idxPath + "'.");
        }
        BTree tree;
        if (BTree::open(idxPm, tree) != Status::Ok) {
            throw std::runtime_error("No se pudo inicializar raiz del BTree en: '" + idxPath + "'.");
        }
        idxPm.flush();
    }
}

size_t StorageAdapter::tableRecordCount(const std::string& tableName) const {
    const std::string tableKey = semantic::toLowerAscii(tableName);
    const std::string tablePath = resolveTablePath(tableName);

    std::error_code ec;
    if (!std::filesystem::exists(tablePath, ec) || ec) {
        return 0;
    }

    std::shared_lock<std::shared_mutex> lock(mutexForTable(tableKey));
    PageManager heapPm;
    if (PageManager::open(tablePath, pageSize_, heapPm) != Status::Ok) {
        return 0;
    }
    HeapFile heap(heapPm);
    return heap.recordCount();
}

} // namespace engine
