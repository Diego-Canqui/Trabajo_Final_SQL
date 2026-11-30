# Plan de Trabajo y División de Tareas — Trabajo Final EDA

**Proyecto:** Motor de Ejecución SQL en Disco y Servidor Concurrente (`Trabajo_Final_SQL`)  
**Integrantes:**
- **Diego Canqui** — Motor de Almacenamiento Thread-Safe + Motor de Ejecución AST + Dataset
- **Diego Villanueva** — Protocolo TCP + Servidor Concurrente (`db_server`) + Cliente REPL (`db_client`) + Pruebas de Concurrencia

**Fechas clave:**
- **Entrega (GitHub + Informe PDF):** Miércoles 9 de diciembre
- **Exposición y Demo en Vivo:** Viernes 11 de diciembre

---

## 1. Regla de Oro para NO solaparnos (Cero Conflictos en Git)

Cada integrante trabaja en **carpetas y archivos distintos** y en su propia rama (`feat/execution-engine` y `feat/network-tcp`).  
El único punto de unión entre el trabajo de ambos es el **Contrato de Interfaz Congelado** (`execution_engine/engine_interface.h`):

```cpp
// execution_engine/engine_interface.h
#pragma once
#include <string>
#include <vector>

namespace engine {

struct QueryResult {
    bool ok = false;
    std::string errorStage;      // "", "LEXER", "PARSER", "SEMANTIC", "EXECUTION"
    std::string errorMessage;
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
    double elapsedMs = 0.0;
};

// Interfaz thread-safe: puede ser llamada simultáneamente desde N hilos cliente
class IQueryEngine {
public:
    virtual ~IQueryEngine() = default;
    virtual QueryResult executeSQL(const std::string& sql) const = 0;
};

} // namespace engine
```

> **Ventaja:** Diego Villanueva puede desarrollar y probar el 100% del protocolo TCP, `db_server` multihilo y `db_client` desde el día 1 usando un `MockQueryEngine` (que hereda de `IQueryEngine` y devuelve datos de prueba), sin esperar a que el motor en disco esté terminado. Al integrar, solo se conecta el motor real en `server_main.cpp`.

---

## 2. División Detallada de Responsabilidades

### Persona 1: Diego Canqui — Disco Thread-Safe + Motor de Ejecución SQL
**Rama sugerida:** `feat/execution-engine`  
**Puntaje directo en rúbrica:** Integración Disco & Thread-Safety (4.0 pts) + Motor de Ejecución & Evaluador AST (4.0 pts)

#### Archivos de su propiedad exclusiva:
- `storage_engine/common/Types.h` — Agregar `ValueKind::Float` y `ValueKind::Bool`.
- `storage_engine/storage/Value.h` / `Value.cpp` — Serialización y deserialización de `FLOAT` y `BOOLEAN` (manteniendo compatibilidad con `INT` y `VARCHAR`).
- `execution_engine/engine_interface.h` — Contrato compartido `IQueryEngine` / `QueryResult`.
- `execution_engine/storage_adapter.h` / `.cpp` — Adaptador `StorageEngine` / `TableScanner`:
  - Lectura secuencial (**SeqScan**) *thread-safe* con cursor/descriptor independiente por hilo (sin *data races* en `seekg`/`read`).
  - Sincronización segura (`std::shared_mutex` / instancias de lectura por consulta).
  - Uso opcional de `BTree` (Fase 1) para búsquedas exactas por llave primaria `INT` en `WHERE`.
- `execution_engine/expression_evaluator.h` / `.cpp` — Evaluador *stateless* en postorden del AST (`BinaryExprNode`, `ColumnNode`, `LiteralNode`):
  - Operadores relacionales: `=`, `<>`, `<`, `>`, `<=`, `>=`.
  - Operadores lógicos: `AND`, `OR`.
  - Operadores aritméticos (`+`, `-`, `*`, `/`) y **promoción numérica `INT → FLOAT`**.
- `execution_engine/query_executor.h` / `.cpp` — Implementación real de `IQueryEngine`:
  - Ejecuta `Lexer → Parser LL(1) → SemanticAnalyzer → TableScanner → ExpressionEvaluator → Proyección SELECT`.
  - Mide tiempo de ejecución en milisegundos (`std::chrono`).
- `tools/seed_data.cpp` — Programa que puebla en `data/` las **3 tablas** de `schema.csv` (`empleados`, `departamentos`, `proyectos`) con **≥ 1,000 registros cada una** (y sus índices B+).
- `tests/test_execution.cpp` — Pruebas unitarias (SELECT `*` y parcial, WHERE simple/compuesto, 0 filas, errores) y prueba multihilo directa del motor.

---

### Persona 2: Diego Villanueva — Protocolo TCP + Servidor Concurrente + Cliente REPL
**Rama sugerida:** `feat/network-tcp`  
**Puntaje directo en rúbrica:** Servidor Concurrente TCP y Pruebas (5.0 pts)

#### Archivos de su propiedad exclusiva:
- `network/protocol.h` / `network/protocol.cpp` — Protocolo de mensajería sobre TCP:
  - Framing robusto basado en **prefijo de longitud** (4 bytes `uint32_t` en network byte order) o delimitador `<EOF>`, con funciones `sendAll()` / `recvAll()` que soporten **lecturas fragmentadas en red**.
  - Serialización/deserialización de peticiones SQL y respuestas diferenciando claramente `OK` (columnas, filas, conteo, `elapsedMs`) y `ERROR` (etapa y mensaje).
- `network/tcp_server.h` / `network/tcp_server.cpp` — Servidor TCP concurrente:
  - Socket de escucha en puerto configurable (por defecto `5432`, con `SO_REUSEADDR`).
  - Ignorar `SIGPIPE` para que un cliente que cierre con `Ctrl+C` no mate al servidor.
  - Concurrencia por cliente usando `std::thread` (con gestión limpia de hilos) o **Thread Pool**.
  - Aislamiento de fallos por sesión: excepciones, errores SQL o desconexiones abruptas solo afectan a ese cliente y liberan sus recursos.
- `network/server_main.cpp` — Ejecutable **`db_server`**:
  - Acepta parámetros (ej. `./db_server --port 5432 --schema data/schema.csv`).
  - Inicializa `CatalogManager`, el motor de ejecución y arranca `TCPServer`.
- `network/tcp_client.h` / `network/tcp_client.cpp` y `network/client_main.cpp` — Ejecutable **`db_client`**:
  - Conexión por IP y puerto (ej. `./db_client 127.0.0.1 5432`).
  - Consola interactiva (REPL): acumula entrada hasta `;`, soporta comandos como `exit` / `quit`.
  - Renderiza resultados en **tabla alineada** + total de filas recuperadas + tiempo en ms, o muestra el mensaje de error claramente.
- `tests/test_network.cpp` — Pruebas del protocolo (mensajes fragmentados, respuestas grandes, errores) y pruebas de servidor usando `MockQueryEngine`.
- `scripts/test_concurrency.sh` — Script automatizado que lanza **5 clientes simultáneos** contra `db_server` consultando la misma tabla, enviando consultas inválidas y simulando desconexión abrupta (`Ctrl+C` / `kill`).

---

## 3. Trabajo Compartido (Al Finalizar)

| Entregable | Diego Canqui | Diego Villanueva |
|---|---|---|
| **Integración (`Makefile` / `CMakeLists.txt`)** | Conectar `execution_engine` en `Makefile` | Conectar `network` (`db_server`, `db_client`) y reemplazar `MockQueryEngine` por el motor real |
| **Pruebas de validación (§6 del PDF)** | Verificar exactitud de filtros, tipos y 0 filas sobre las 3 tablas (≥ 1,000 registros) | Ejecutar batería de 5 clientes concurrentes, errores y `Ctrl+C` sin mezcla de tramas |
| **Informe Final PDF (3.0 pts)** | Arquitectura del motor de ejecución, serialización `Value`, estrategia de sincronización en disco y B+ Tree | Diagrama cliente–servidor multihilo, especificación del protocolo TCP, aislamiento de fallos y capturas de concurrencia |
| **Exposición en Vivo (4.0 pts)** | Sustenta Fase 1 + Integración Disco/Catálogo + Evaluador AST / `QueryExecutor` | Sustenta Protocolo TCP + `db_server` multihilo + `db_client` + Demo de concurrencia |

---

## 4. Checklist de Aceptación (Sección 6 del PDF)

Antes de entregar, verificar juntos que todo esto pase sin fallos:
- [ ] Compila desde cero con `make` (`-pthread`) sin errores.
- [ ] 3 tablas pobladas en disco con ≥ 1,000 registros cada una.
- [ ] `SELECT *` y proyección de columnas específicas funcionan correctamente.
- [ ] Filtros `WHERE` con `=`, `<>`, `<`, `>`, `<=`, `>=`, `AND`, `OR` y promoción `INT → FLOAT`.
- [ ] Consultas válidas que devuelven **0 filas** no generan error ni cortan la conexión.
- [ ] **5 clientes simultáneos** consultando la misma tabla devuelven resultados exactos sin corrupción ni mezcla de tramas.
- [ ] Errores léxicos/sintácticos/semánticos y `Ctrl+C` en un cliente no afectan al servidor ni a los demás clientes.
