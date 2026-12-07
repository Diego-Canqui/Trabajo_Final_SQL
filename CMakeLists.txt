cmake_minimum_required(VERSION 3.16)
project(Trabajo_Final_SQL LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)

find_package(Threads REQUIRED)

# ==============================================================================
# Fase 1: Motor de Almacenamiento en Disco + Arbol B+
# ==============================================================================
add_library(storage_core STATIC
  storage_engine/storage/Value.cpp
  storage_engine/storage/Tuple.cpp
  storage_engine/storage/SlottedPage.cpp
  storage_engine/storage/PageManager.cpp
  storage_engine/storage/HeapFile.cpp
  storage_engine/index/BTreeNode.cpp
  storage_engine/index/BTreeWrite.cpp
  storage_engine/index/BTreeRead.cpp
  storage_engine/index/TreePrinter.cpp
  storage_engine/bench/Metrics.cpp
  storage_engine/bench/DataGen.cpp
  storage_engine/bench/Benchmark.cpp
)
target_include_directories(storage_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/storage_engine)

# ==============================================================================
# Fase 2: Compilador SQL (Lexer + Parser LL(1) + Analizador Semantico)
# ==============================================================================
add_library(compiler_core STATIC
  lexer/lexer.cpp
  parser_ll1/grammar.cpp
  parser_ll1/parse_table.cpp
  parser_ll1/parser.cpp
  semantic_analyzer/ast.cpp
  semantic_analyzer/catalog.cpp
  semantic_analyzer/ast_builder.cpp
  semantic_analyzer/semantic_analyzer.cpp
)
target_include_directories(compiler_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# CLIs de utilidad de la Fase 2
add_executable(semantic_cli semantic_analyzer/main.cpp)
target_link_libraries(semantic_cli PRIVATE compiler_core)

# ==============================================================================
# Motor de Ejecucion SQL en Disco (Thread-Safe + Evaluador AST)
# ==============================================================================
add_library(execution_core STATIC
  execution_engine/storage_adapter.cpp
  execution_engine/expression_evaluator.cpp
  execution_engine/query_executor.cpp
)
target_include_directories(execution_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(execution_core PUBLIC storage_core compiler_core Threads::Threads)

add_executable(seed_data tools/seed_data.cpp)
target_link_libraries(seed_data PRIVATE execution_core)

# ==============================================================================
# Capa de Red TCP (Servidor Concurrente + Cliente REPL)
# ==============================================================================
add_library(network_core STATIC
  network/protocol.cpp
  network/tcp_server.cpp
  network/tcp_client.cpp
)
target_include_directories(network_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(network_core PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(network_core PUBLIC ws2_32)
endif()

add_executable(db_server network/server_main.cpp)
target_link_libraries(db_server PRIVATE network_core execution_core)

add_executable(db_client network/client_main.cpp)
target_link_libraries(db_client PRIVATE network_core)

# ==============================================================================
# Tests (Fase 1 + Fase 2 + Motor de Ejecucion + Red TCP)
# ==============================================================================
enable_testing()

# Tests Fase 1 (Storage + B+ Tree)
add_executable(tests_phase1
  tests/phase1/test_main.cpp
  tests/phase1/test_value.cpp
  tests/phase1/test_tuple.cpp
  tests/phase1/test_storage.cpp
  tests/phase1/test_datagen.cpp
  tests/phase1/test_tree_printer.cpp
  tests/phase1/test_page_manager.cpp
  tests/phase1/test_btree_node.cpp
  tests/phase1/test_btree_write.cpp
  tests/phase1/test_btree_read.cpp
  tests/phase1/test_tree_invariants.cpp
)
target_link_libraries(tests_phase1 PRIVATE storage_core)
target_include_directories(tests_phase1 PRIVATE tests/phase1)

add_test(NAME p1_value        COMMAND tests_phase1 --suite value)
add_test(NAME p1_tuple        COMMAND tests_phase1 --suite tuple)
add_test(NAME p1_datagen      COMMAND tests_phase1 --suite datagen)
add_test(NAME p1_storage      COMMAND tests_phase1 --suite storage)
add_test(NAME p1_tree_printer COMMAND tests_phase1 --suite tree_printer)
add_test(NAME p1_page_manager COMMAND tests_phase1 --suite page_manager)
add_test(NAME p1_btree_node   COMMAND tests_phase1 --suite btree_node)
add_test(NAME p1_btree_write  COMMAND tests_phase1 --suite btree_write)
add_test(NAME p1_btree_read   COMMAND tests_phase1 --suite btree_read)
add_test(NAME p1_invariants   COMMAND tests_phase1 --suite invariants)

# Tests Fase 2 (Lexer + Parser + Catalog + Semantic)
add_executable(test_lexer tests/phase2/test_lexer.cpp)
target_link_libraries(test_lexer PRIVATE compiler_core)

add_executable(test_grammar tests/phase2/test_grammar.cpp)
target_link_libraries(test_grammar PRIVATE compiler_core)

add_executable(test_parser tests/phase2/test_parser.cpp)
target_link_libraries(test_parser PRIVATE compiler_core)

add_executable(test_catalog tests/phase2/test_catalog.cpp)
target_link_libraries(test_catalog PRIVATE compiler_core)

add_executable(test_semantic tests/phase2/test_semantic.cpp)
target_link_libraries(test_semantic PRIVATE compiler_core)

add_test(NAME p2_lexer    COMMAND test_lexer)
add_test(NAME p2_grammar  COMMAND test_grammar)
add_test(NAME p2_parser   COMMAND test_parser)
add_test(NAME p2_catalog  COMMAND test_catalog)
add_test(NAME p2_semantic COMMAND test_semantic)

# Tests Motor de Ejecucion SQL + Concurrencia
add_executable(test_execution tests/test_execution.cpp)
target_link_libraries(test_execution PRIVATE execution_core)
add_test(NAME execution_engine COMMAND test_execution)

# Tests Red TCP + Concurrencia
add_executable(test_network tests/test_network.cpp)
target_link_libraries(test_network PRIVATE network_core)
add_test(NAME network_tcp COMMAND test_network)
