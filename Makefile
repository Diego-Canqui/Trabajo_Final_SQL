CXX      = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -g -pthread
INCLUDES = -I. -Istorage_engine

BUILD_DIR = build

STORAGE_SRCS = \
	storage_engine/storage/Value.cpp \
	storage_engine/storage/Tuple.cpp \
	storage_engine/storage/SlottedPage.cpp \
	storage_engine/storage/PageManager.cpp \
	storage_engine/storage/HeapFile.cpp \
	storage_engine/index/BTreeNode.cpp \
	storage_engine/index/BTreeWrite.cpp \
	storage_engine/index/BTreeRead.cpp \
	storage_engine/index/TreePrinter.cpp \
	storage_engine/bench/Metrics.cpp \
	storage_engine/bench/DataGen.cpp \
	storage_engine/bench/Benchmark.cpp

COMPILER_SRCS = \
	lexer/lexer.cpp \
	parser_ll1/grammar.cpp \
	parser_ll1/parse_table.cpp \
	parser_ll1/parser.cpp \
	semantic_analyzer/ast.cpp \
	semantic_analyzer/catalog.cpp \
	semantic_analyzer/ast_builder.cpp \
	semantic_analyzer/semantic_analyzer.cpp

EXECUTION_SRCS = \
	execution_engine/storage_adapter.cpp \
	execution_engine/expression_evaluator.cpp \
	execution_engine/query_executor.cpp

NETWORK_SRCS = \
	network/protocol.cpp \
	network/tcp_server.cpp \
	network/tcp_client.cpp

STORAGE_OBJS   = $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(STORAGE_SRCS))
COMPILER_OBJS  = $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(COMPILER_SRCS))
EXECUTION_OBJS = $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(EXECUTION_SRCS))
NETWORK_OBJS   = $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(NETWORK_SRCS))

P1_TEST_SRCS = \
	tests/phase1/test_main.cpp \
	tests/phase1/test_value.cpp \
	tests/phase1/test_tuple.cpp \
	tests/phase1/test_storage.cpp \
	tests/phase1/test_datagen.cpp \
	tests/phase1/test_tree_printer.cpp \
	tests/phase1/test_page_manager.cpp \
	tests/phase1/test_btree_node.cpp \
	tests/phase1/test_btree_write.cpp \
	tests/phase1/test_btree_read.cpp \
	tests/phase1/test_tree_invariants.cpp

all: semantic_cli seed_data db_server db_client tests_phase1 test_lexer test_grammar test_parser test_catalog test_semantic test_execution test_network

$(BUILD_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/libstorage_core.a: $(STORAGE_OBJS)
	ar rcs $@ $^

$(BUILD_DIR)/libcompiler_core.a: $(COMPILER_OBJS)
	ar rcs $@ $^

$(BUILD_DIR)/libexecution_core.a: $(EXECUTION_OBJS)
	ar rcs $@ $^

$(BUILD_DIR)/libnetwork_core.a: $(NETWORK_OBJS)
	ar rcs $@ $^

seed_data: tools/seed_data.cpp $(BUILD_DIR)/libexecution_core.a $(BUILD_DIR)/libstorage_core.a $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

db_server: network/server_main.cpp $(BUILD_DIR)/libnetwork_core.a $(BUILD_DIR)/libexecution_core.a $(BUILD_DIR)/libstorage_core.a $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

db_client: network/client_main.cpp $(BUILD_DIR)/libnetwork_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

test_execution: tests/test_execution.cpp $(BUILD_DIR)/libexecution_core.a $(BUILD_DIR)/libstorage_core.a $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

test_network: tests/test_network.cpp $(BUILD_DIR)/libnetwork_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

semantic_cli: semantic_analyzer/main.cpp $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

tests_phase1: $(P1_TEST_SRCS) $(BUILD_DIR)/libstorage_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) -Itests/phase1 $^ -o $(BUILD_DIR)/$@

test_lexer: tests/phase2/test_lexer.cpp $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

test_grammar: tests/phase2/test_grammar.cpp $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

test_parser: tests/phase2/test_parser.cpp $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

test_catalog: tests/phase2/test_catalog.cpp $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

test_semantic: tests/phase2/test_semantic.cpp $(BUILD_DIR)/libcompiler_core.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $^ -o $(BUILD_DIR)/$@

test: tests_phase1 test_lexer test_grammar test_parser test_catalog test_semantic test_execution test_network
	@echo "=== Running Phase 1 tests ==="
	./$(BUILD_DIR)/tests_phase1
	@echo "=== Running Phase 2 tests ==="
	./$(BUILD_DIR)/test_lexer
	./$(BUILD_DIR)/test_grammar
	./$(BUILD_DIR)/test_parser
	./$(BUILD_DIR)/test_catalog
	./$(BUILD_DIR)/test_semantic
	@echo "=== Running Execution Engine tests ==="
	./$(BUILD_DIR)/test_execution
	@echo "=== Running Network tests ==="
	./$(BUILD_DIR)/test_network

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all test clean semantic_cli seed_data db_server db_client tests_phase1 test_lexer test_grammar test_parser test_catalog test_semantic test_execution test_network
