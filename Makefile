# Variables
CC 				:= gcc
# Compiler flags exercised by optimized execution tests and WACC *-opt targets.
OPT_TEST_FLAGS ?= -opt
# -Wenum-conversion catches passing one enum type where another is expected
# (e.g. an ALUOp where a MachineInstrType belongs); GCC and Clang both accept it.
CFLAGS_COMMON ?= -Wall -Wenum-conversion
OPT_DEBUG := -O0
OPT_RELEASE := -O3
DEBUG_INFO := -g
CFLAGS_DEBUG ?= $(CFLAGS_COMMON) $(OPT_DEBUG) $(DEBUG_INFO)
CFLAGS_RELEASE ?= $(CFLAGS_COMMON) $(OPT_RELEASE)
# Rebuild a translation unit when any header it includes changes.
DEPFLAGS := -MMD -MP
LDFLAGS_DEBUG ?=
LDFLAGS_RELEASE ?=

SRC_DIR		:= src
BUILD_ROOT := build
DEBUG_DIR := $(BUILD_ROOT)/debug
RELEASE_DIR := $(BUILD_ROOT)/release
DEBUG_OBJ_DIR := $(DEBUG_DIR)/objfiles
RELEASE_OBJ_DIR := $(RELEASE_DIR)/objfiles
TEST_PREPROCESS_DIR := tests/preprocess
TEST_PREPROCESS_INVALID_DIR := tests/preprocess_invalid
TEST_LEXER_DIR := tests/lexer
TEST_LEXER_INVALID_DIR := tests/lexer_invalid
TEST_PARSER_DIR := tests/parser
TEST_PARSER_INVALID_DIR := tests/parser_invalid
TEST_IDENTS_DIR := tests/idents
TEST_IDENTS_INVALID_DIR := tests/idents_invalid
TEST_LABELS_DIR := tests/labels
TEST_LABELS_INVALID_DIR := tests/labels_invalid
TEST_DEBUG_INFO_DIR := tests/debug_info
TEST_TYPES_DIR := tests/types
TEST_TYPES_INVALID_DIR := tests/types_invalid
TEST_CFG_DIR := tests/cfg
TEST_CALL_GRAPH_DIR := tests/call_graph
TEST_OPT_DIR := tests/opt
TEST_ASSEMBLY_DIR := tests/assembly
TAC_INTERP_TESTS := tac_interpreter
TAC_INTERP_TEST_SRC := tests/tac_interpreter_tests.c
TAC_EXEC_TESTS := tac_exec
EXEC_TEST_MODES := default opt
TAC_EXEC_TEST_SRC := tests/tac_exec_tests.c
EMU_EXEC_TESTS := emu_exec
EMU_EXEC_TEST_SRC := tests/emu_exec_tests.c
EMU_EXEC_FULL_TESTS := emu_exec_full
EMU_EXEC_FULL_TEST_SRC := tests/emu_exec_full_tests.c
EMULATOR_SIMPLE_DIR := ../../Dioptase-Emulators/Dioptase-Emulator-Simple
EMULATOR_SIMPLE_DEBUG := $(EMULATOR_SIMPLE_DIR)/target/debug/Dioptase-Emulator-Simple
EMULATOR_SIMPLE_RELEASE := $(EMULATOR_SIMPLE_DIR)/target/release/Dioptase-Emulator-Simple
EMULATOR_FULL_DIR := ../../Dioptase-Emulators/Dioptase-Emulator-Full
EMULATOR_FULL_DEBUG := $(EMULATOR_FULL_DIR)/target/debug/Dioptase-Emulator-Full
EMULATOR_FULL_RELEASE := $(EMULATOR_FULL_DIR)/target/release/Dioptase-Emulator-Full
ASSEMBLER_DIR := ../../Dioptase-Assembler
ASSEMBLER_DEBUG := $(ASSEMBLER_DIR)/build/debug/basm
ASSEMBLER_RELEASE := $(ASSEMBLER_DIR)/build/release/basm
STACK_ROOT := $(abspath ../..)

C_SRCS 		:= $(wildcard $(SRC_DIR)/*.c)
DEBUG_OBJFILES 	:= $(patsubst %.c, $(DEBUG_OBJ_DIR)/%.o, $(notdir $(C_SRCS)))
RELEASE_OBJFILES 	:= $(patsubst %.c, $(RELEASE_OBJ_DIR)/%.o, $(notdir $(C_SRCS)))
DEBUG_OBJFILES_NO_MAIN := $(filter-out $(DEBUG_OBJ_DIR)/main.o,$(DEBUG_OBJFILES))
RELEASE_OBJFILES_NO_MAIN := $(filter-out $(RELEASE_OBJ_DIR)/main.o,$(RELEASE_OBJFILES))
TAC_INTERP_TEST_OBJ_DEBUG := $(DEBUG_OBJ_DIR)/tac_interpreter_tests.o
TAC_INTERP_TEST_OBJ_RELEASE := $(RELEASE_OBJ_DIR)/tac_interpreter_tests.o
TAC_INTERP_TEST_EXEC_DEBUG := $(DEBUG_DIR)/tac_interpreter_tests
TAC_INTERP_TEST_EXEC_RELEASE := $(RELEASE_DIR)/tac_interpreter_tests
TAC_EXEC_TEST_OBJ_DEBUG := $(DEBUG_OBJ_DIR)/tac_exec_tests.o
TAC_EXEC_TEST_OBJ_RELEASE := $(RELEASE_OBJ_DIR)/tac_exec_tests.o
TAC_EXEC_TEST_EXEC_DEBUG := $(DEBUG_DIR)/tac_exec_tests
TAC_EXEC_TEST_EXEC_RELEASE := $(RELEASE_DIR)/tac_exec_tests
EMU_EXEC_TEST_OBJ_DEBUG := $(DEBUG_OBJ_DIR)/emu_exec_tests.o
EMU_EXEC_TEST_OBJ_RELEASE := $(RELEASE_OBJ_DIR)/emu_exec_tests.o
EMU_EXEC_TEST_EXEC_DEBUG := $(DEBUG_DIR)/emu_exec_tests
EMU_EXEC_TEST_EXEC_RELEASE := $(RELEASE_DIR)/emu_exec_tests
EMU_EXEC_FULL_TEST_OBJ_DEBUG := $(DEBUG_OBJ_DIR)/emu_exec_full_tests.o
EMU_EXEC_FULL_TEST_OBJ_RELEASE := $(RELEASE_OBJ_DIR)/emu_exec_full_tests.o
EMU_EXEC_FULL_TEST_EXEC_DEBUG := $(DEBUG_DIR)/emu_exec_full_tests
EMU_EXEC_FULL_TEST_EXEC_RELEASE := $(RELEASE_DIR)/emu_exec_full_tests
WACC_TEST_DIR := tests/writing-a-c-compiler-tests
WACC_TEST_RUNNER := $(WACC_TEST_DIR)/test_compiler
WACC_TAC_WRAPPER := tests/wacc_tac_compiler.py
WACC_CH19_RUNTIME := tests/wacc_ch19_runtime.py
WACC_CORE_CHAPTER ?= 10
WACC_EXTRA_CHAPTERS ?= 12 14 15 16 17 18
WACC_ARGS ?=
# Exit statuses that count as rejecting an invalid WACC program: the front-end
# stages only (BCC_EXIT_INPUT..BCC_EXIT_TYPES in src/exit_codes.h). Without this,
# the runner accepts any non-zero status, so a segfault, an internal compiler
# error (7), or a link failure (6) would mask a missing diagnostic.
WACC_EXPECTED_ERROR_CODES ?= 1 2 3 4 5
WACC_ERROR_CODE_ARGS := --expected-error-codes $(WACC_EXPECTED_ERROR_CODES)
WACC_EXTRA_CREDIT ?= --bitwise --compound --increment --goto --switch --nan --union
# Skip tests that exercise types or libraries the compiler does not support.
WACC_SKIP_TYPES ?= long double float
WACC_TAC_SKIP_TYPES ?= $(WACC_SKIP_TYPES)
WACC_EMU_SKIP_TYPES ?= $(WACC_SKIP_TYPES)
WACC_TAC_SKIP_ARGS ?= --skip-libraries --skip-types $(WACC_TAC_SKIP_TYPES)
WACC_EMU_SKIP_ARGS ?= --skip-types $(WACC_EMU_SKIP_TYPES) --skip-stdout
WACC_COMPILER_OPTIONS ?=
WACC_TEST_MODE := default
WACC_EMU_ASSEMBLER ?= $(ASSEMBLER_DEBUG)
WACC_EMU_EMULATOR ?= $(EMULATOR_SIMPLE_DEBUG)
WACC_KERNEL_EMU_ASSEMBLER ?= $(ASSEMBLER_DEBUG)
WACC_KERNEL_EMU_EMULATOR ?= $(EMULATOR_FULL_DEBUG)

EXECUTABLE 			:= bcc
DEBUG_EXEC := $(DEBUG_DIR)/$(EXECUTABLE)
RELEASE_EXEC := $(RELEASE_DIR)/$(EXECUTABLE)
PREPROCESS_SRCS := $(wildcard $(TEST_PREPROCESS_DIR)/*.c)
PREPROCESS_TESTS := $(patsubst $(TEST_PREPROCESS_DIR)/%.c,%, $(PREPROCESS_SRCS))
PREPROCESS_INVALID_SRCS := $(wildcard $(TEST_PREPROCESS_INVALID_DIR)/*.c)
PREPROCESS_INVALID_TESTS := $(patsubst $(TEST_PREPROCESS_INVALID_DIR)/%.c,%, $(PREPROCESS_INVALID_SRCS))
LEXER_SRCS := $(wildcard $(TEST_LEXER_DIR)/*.c)
LEXER_TESTS := $(patsubst $(TEST_LEXER_DIR)/%.c,%, $(LEXER_SRCS))
LEXER_INVALID_SRCS := $(wildcard $(TEST_LEXER_INVALID_DIR)/*.c)
LEXER_INVALID_TESTS := $(patsubst $(TEST_LEXER_INVALID_DIR)/%.c,%, $(LEXER_INVALID_SRCS))
PARSER_SRCS := $(wildcard $(TEST_PARSER_DIR)/*.c)
PARSER_TESTS := $(patsubst $(TEST_PARSER_DIR)/%.c,%, $(PARSER_SRCS))
PARSER_INVALID_SRCS := $(wildcard $(TEST_PARSER_INVALID_DIR)/*.c)
PARSER_INVALID_TESTS := $(patsubst $(TEST_PARSER_INVALID_DIR)/%.c,%, $(PARSER_INVALID_SRCS))
IDENTS_SRCS := $(wildcard $(TEST_IDENTS_DIR)/*.c)
IDENTS_TESTS := $(patsubst $(TEST_IDENTS_DIR)/%.c,%, $(IDENTS_SRCS))
IDENTS_INVALID_SRCS := $(wildcard $(TEST_IDENTS_INVALID_DIR)/*.c)
IDENTS_INVALID_TESTS := $(patsubst $(TEST_IDENTS_INVALID_DIR)/%.c,%, $(IDENTS_INVALID_SRCS))
LABELS_SRCS := $(wildcard $(TEST_LABELS_DIR)/*.c)
LABELS_TESTS := $(patsubst $(TEST_LABELS_DIR)/%.c,%, $(LABELS_SRCS))
LABELS_INVALID_SRCS := $(wildcard $(TEST_LABELS_INVALID_DIR)/*.c)
LABELS_INVALID_TESTS := $(patsubst $(TEST_LABELS_INVALID_DIR)/%.c,%, $(LABELS_INVALID_SRCS))
DEBUG_INFO_SRCS := $(wildcard $(TEST_DEBUG_INFO_DIR)/*.c)
DEBUG_INFO_TESTS := $(patsubst $(TEST_DEBUG_INFO_DIR)/%.c,%, $(DEBUG_INFO_SRCS))
TYPES_SRCS := $(wildcard $(TEST_TYPES_DIR)/*.c)
TYPES_TESTS := $(patsubst $(TEST_TYPES_DIR)/%.c,%, $(TYPES_SRCS))
TYPES_INVALID_SRCS := $(wildcard $(TEST_TYPES_INVALID_DIR)/*.c)
TYPES_INVALID_TESTS := $(patsubst $(TEST_TYPES_INVALID_DIR)/%.c,%, $(TYPES_INVALID_SRCS))
CFG_SRCS := $(wildcard $(TEST_CFG_DIR)/*.c)
CFG_TESTS := $(patsubst $(TEST_CFG_DIR)/%.c,%, $(CFG_SRCS))
CALL_GRAPH_SRCS := $(wildcard $(TEST_CALL_GRAPH_DIR)/*.c)
CALL_GRAPH_TESTS := $(patsubst $(TEST_CALL_GRAPH_DIR)/%.c,%, $(CALL_GRAPH_SRCS))
OPT_SRCS := $(wildcard $(TEST_OPT_DIR)/*.c)
OPT_TESTS := $(patsubst $(TEST_OPT_DIR)/%.c,%, $(OPT_SRCS))
ASSEMBLY_SRCS := $(wildcard $(TEST_ASSEMBLY_DIR)/*.c)
ASSEMBLY_TESTS := $(patsubst $(TEST_ASSEMBLY_DIR)/%.c,%, $(ASSEMBLY_SRCS))

# Rule to build the main executable
all: debug

debug: $(DEBUG_EXEC)

release: $(RELEASE_EXEC)

$(DEBUG_EXEC): $(DEBUG_OBJFILES) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(LDFLAGS_DEBUG) -o $@ $(DEBUG_OBJFILES)

$(RELEASE_EXEC): $(RELEASE_OBJFILES) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(LDFLAGS_RELEASE) -o $@ $(RELEASE_OBJFILES)

# Rule to generate .o files from .c files
$(DEBUG_OBJ_DIR)/%.o: $(SRC_DIR)/%.c | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(DEPFLAGS) -c $< -o $@

$(RELEASE_OBJ_DIR)/%.o: $(SRC_DIR)/%.c | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(DEPFLAGS) -c $< -o $@

dirs-debug:
	@mkdir -p $(DEBUG_OBJ_DIR) $(DEBUG_DIR)

dirs-release:
	@mkdir -p $(RELEASE_OBJ_DIR) $(RELEASE_DIR)

.PHONY: emulator-debug emulator-release emulator-full-debug emulator-full-release assembler-debug assembler-release

emulator-debug:
	cargo build --manifest-path $(EMULATOR_SIMPLE_DIR)/Cargo.toml

emulator-release:
	cargo build --manifest-path $(EMULATOR_SIMPLE_DIR)/Cargo.toml --release

emulator-full-debug:
	cargo build --manifest-path $(EMULATOR_FULL_DIR)/Cargo.toml

emulator-full-release:
	cargo build --manifest-path $(EMULATOR_FULL_DIR)/Cargo.toml --release

assembler-debug:
	$(MAKE) -C $(ASSEMBLER_DIR) debug

assembler-release:
	$(MAKE) -C $(ASSEMBLER_DIR) release

# Rule to clean up generated files
clean:
	rm -f $(DEBUG_OBJFILES) $(RELEASE_OBJFILES) $(DEBUG_OBJFILES:.o=.d) $(RELEASE_OBJFILES:.o=.d) \
		$(DEBUG_EXEC) $(RELEASE_EXEC) \
		$(TAC_INTERP_TEST_OBJ_DEBUG) $(TAC_INTERP_TEST_OBJ_RELEASE) \
		$(TAC_INTERP_TEST_EXEC_DEBUG) $(TAC_INTERP_TEST_EXEC_RELEASE) \
		$(TAC_EXEC_TEST_OBJ_DEBUG) $(TAC_EXEC_TEST_OBJ_RELEASE) \
		$(TAC_EXEC_TEST_EXEC_DEBUG) $(TAC_EXEC_TEST_EXEC_RELEASE) \
		$(EMU_EXEC_TEST_OBJ_DEBUG) $(EMU_EXEC_TEST_OBJ_RELEASE) \
		$(EMU_EXEC_TEST_EXEC_DEBUG) $(EMU_EXEC_TEST_EXEC_RELEASE) \
		$(EMU_EXEC_FULL_TEST_OBJ_DEBUG) $(EMU_EXEC_FULL_TEST_OBJ_RELEASE) \
		$(EMU_EXEC_FULL_TEST_EXEC_DEBUG) $(EMU_EXEC_FULL_TEST_EXEC_RELEASE) \
		$(DEBUG_OBJ_DIR)/*.d $(RELEASE_OBJ_DIR)/*.d \
		$(TEST_PREPROCESS_DIR)/*.out \
		$(TEST_PREPROCESS_INVALID_DIR)/*.out \
		$(TEST_LEXER_DIR)/*.out \
		$(TEST_LEXER_INVALID_DIR)/*.out \
		$(TEST_PARSER_DIR)/*.out \
		$(TEST_PARSER_INVALID_DIR)/*.out \
		$(TEST_IDENTS_DIR)/*.out \
		$(TEST_IDENTS_INVALID_DIR)/*.out \
		$(TEST_LABELS_DIR)/*.out \
		$(TEST_LABELS_INVALID_DIR)/*.out \
		$(TEST_DEBUG_INFO_DIR)/*.s \
		$(TEST_TYPES_DIR)/*.out \
		$(TEST_TYPES_INVALID_DIR)/*.out \
		$(TEST_CFG_DIR)/*.out \
		$(TEST_CALL_GRAPH_DIR)/*.out \
		$(TEST_OPT_DIR)/*.out \
		$(TEST_ASSEMBLY_DIR)/*.out
	rm -rf $(BUILD_ROOT)/tac_exec $(BUILD_ROOT)/emu_exec $(BUILD_ROOT)/emu_exec_full

# Rule to clean up generated files
purge:
	rm -rf $(BUILD_ROOT)

define RUN_TESTS
	@GREEN="\033[0;32m"; \
	RED="\033[0;31m"; \
	NC="\033[0m"; \
	passed=0; total=$$(( $(words $(PREPROCESS_TESTS)) + $(words $(PREPROCESS_INVALID_TESTS)) + $(words $(LEXER_TESTS)) + $(words $(LEXER_INVALID_TESTS)) + $(words $(PARSER_TESTS)) + $(words $(PARSER_INVALID_TESTS)) + $(words $(IDENTS_TESTS)) + $(words $(IDENTS_INVALID_TESTS)) + $(words $(LABELS_TESTS)) + $(words $(LABELS_INVALID_TESTS)) + $(words $(DEBUG_INFO_TESTS)) + $(words $(TYPES_TESTS)) + $(words $(TYPES_INVALID_TESTS)) + $(words $(CFG_TESTS)) + $(words $(CALL_GRAPH_TESTS)) + $(words $(OPT_TESTS)) + $(words $(ASSEMBLY_TESTS)) + $(words $(TAC_INTERP_TESTS)) + $(words $(EXEC_TEST_MODES)) * ( $(words $(TAC_EXEC_TESTS)) + $(words $(EMU_EXEC_TESTS)) + $(words $(EMU_EXEC_FULL_TESTS)) ) )); \
	echo "Running $(words $(PREPROCESS_TESTS)) preprocess tests:"; \
	for t in $(PREPROCESS_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_PREPROCESS_DIR)/$$t.out"; \
		flags_file="$(TEST_PREPROCESS_DIR)/$$t.flags"; \
		flags=""; \
		if [ -f "$$flags_file" ]; then flags="$$(cat "$$flags_file")"; fi; \
		if $(TEST_EXEC) -preprocess $$flags "$(TEST_PREPROCESS_DIR)/$$t.c" > "$$out" 2>/dev/null; then \
			if diff -u "$(TEST_PREPROCESS_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(PREPROCESS_INVALID_TESTS)) invalid preprocess tests:"; \
	for t in $(PREPROCESS_INVALID_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_PREPROCESS_INVALID_DIR)/$$t.out"; \
		flags_file="$(TEST_PREPROCESS_INVALID_DIR)/$$t.flags"; \
		flags=""; \
		if [ -f "$$flags_file" ]; then flags="$$(cat "$$flags_file")"; fi; \
		if $(TEST_EXEC) -preprocess $$flags "$(TEST_PREPROCESS_INVALID_DIR)/$$t.c" > "$$out" 2>&1; then \
			echo "$$RED FAIL $$NC"; \
		else \
			if [ -f "$(TEST_PREPROCESS_INVALID_DIR)/$$t.ok" ]; then \
				if diff -u "$(TEST_PREPROCESS_INVALID_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
					echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
				else \
					echo "$$RED FAIL $$NC"; \
				fi; \
			else \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			fi; \
		fi; \
	done; \
	echo "\nRunning $(words $(LEXER_TESTS)) lexer tests:"; \
	for t in $(LEXER_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_LEXER_DIR)/$$t.out"; \
		$(TEST_EXEC) -tokens "$(TEST_LEXER_DIR)/$$t.c" > "$$out" 2>/dev/null; \
		if diff -u "$(TEST_LEXER_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
			echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(LEXER_INVALID_TESTS)) invalid lexer tests:"; \
	for t in $(LEXER_INVALID_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_LEXER_INVALID_DIR)/$$t.out"; \
		if $(TEST_EXEC) -tokens "$(TEST_LEXER_INVALID_DIR)/$$t.c" > "$$out" 2>/dev/null; then \
			echo "$$RED FAIL $$NC"; \
		else \
			if [ -f "$(TEST_LEXER_INVALID_DIR)/$$t.ok" ]; then \
				if diff -u "$(TEST_LEXER_INVALID_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
					echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
				else \
					echo "$$RED FAIL $$NC"; \
				fi; \
			else \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			fi; \
		fi; \
	done; \
	echo "\nRunning $(words $(PARSER_TESTS)) parser tests:"; \
	for t in $(PARSER_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_PARSER_DIR)/$$t.out"; \
		$(TEST_EXEC) -ast "$(TEST_PARSER_DIR)/$$t.c" > "$$out" 2>/dev/null; \
			if diff -u "$(TEST_PARSER_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
	done; \
	echo "\nRunning $(words $(PARSER_INVALID_TESTS)) invalid parser tests:"; \
	for t in $(PARSER_INVALID_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_PARSER_INVALID_DIR)/$$t.out"; \
		if $(TEST_EXEC) -ast "$(TEST_PARSER_INVALID_DIR)/$$t.c" > "$$out" 2>&1; then \
			echo "$$RED FAIL $$NC"; \
		else \
			if [ -f "$(TEST_PARSER_INVALID_DIR)/$$t.ok" ]; then \
				if diff -u "$(TEST_PARSER_INVALID_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
					echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
				else \
					echo "$$RED FAIL $$NC"; \
				fi; \
			else \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			fi; \
		fi; \
	done; \
	echo "\nRunning $(words $(IDENTS_TESTS)) identifier resolution tests:"; \
	for t in $(IDENTS_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_IDENTS_DIR)/$$t.out"; \
		if $(TEST_EXEC) -idents "$(TEST_IDENTS_DIR)/$$t.c" > "$$out" 2>/dev/null; then \
			if diff -u "$(TEST_IDENTS_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(IDENTS_INVALID_TESTS)) invalid identifier resolution tests:"; \
	for t in $(IDENTS_INVALID_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_IDENTS_INVALID_DIR)/$$t.out"; \
		if $(TEST_EXEC) -idents "$(TEST_IDENTS_INVALID_DIR)/$$t.c" > "$$out" 2>&1; then \
			echo "$$RED FAIL $$NC"; \
		else \
			if [ -f "$(TEST_IDENTS_INVALID_DIR)/$$t.ok" ]; then \
				if diff -u "$(TEST_IDENTS_INVALID_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
					echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
				else \
					echo "$$RED FAIL $$NC"; \
				fi; \
			else \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			fi; \
		fi; \
	done; \
	echo "\nRunning $(words $(LABELS_TESTS)) labeling tests:"; \
	for t in $(LABELS_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_LABELS_DIR)/$$t.out"; \
		if $(TEST_EXEC) -labels "$(TEST_LABELS_DIR)/$$t.c" > "$$out" 2>/dev/null; then \
			if diff -u "$(TEST_LABELS_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(LABELS_INVALID_TESTS)) invalid labeling tests:"; \
	for t in $(LABELS_INVALID_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_LABELS_INVALID_DIR)/$$t.out"; \
		if $(TEST_EXEC) -labels "$(TEST_LABELS_INVALID_DIR)/$$t.c" > "$$out" 2>&1; then \
			echo "$$RED FAIL $$NC"; \
		else \
			if [ -f "$(TEST_LABELS_INVALID_DIR)/$$t.ok" ]; then \
				if diff -u "$(TEST_LABELS_INVALID_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
					echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
				else \
					echo "$$RED FAIL $$NC"; \
				fi; \
			else \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			fi; \
		fi; \
	done; \
	echo "\nRunning $(words $(DEBUG_INFO_TESTS)) debug info tests:"; \
	for t in $(DEBUG_INFO_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_DEBUG_INFO_DIR)/$$t.s"; \
		rm -f "$$out"; \
		if $(TEST_EXEC) -g -s -o "$$out" "$(TEST_DEBUG_INFO_DIR)/$$t.c" >/dev/null 2>&1; then \
			ok=1; \
			if [ -f "$(TEST_DEBUG_INFO_DIR)/$$t.ok" ]; then \
				while IFS= read -r line; do \
					if ! grep -Fq "$$line" "$$out"; then \
						ok=0; \
						break; \
					fi; \
				done < "$(TEST_DEBUG_INFO_DIR)/$$t.ok"; \
			else \
				ok=0; \
			fi; \
			if [ $$ok -eq 1 ]; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(TYPES_TESTS)) typechecking tests:"; \
	for t in $(TYPES_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_TYPES_DIR)/$$t.out"; \
		flags_file="$(TEST_TYPES_DIR)/$$t.flags"; \
		flags=""; \
		if [ -f "$$flags_file" ]; then flags="$$(cat "$$flags_file")"; fi; \
		if $(TEST_EXEC) -types $$flags "$(TEST_TYPES_DIR)/$$t.c" > "$$out" 2>/dev/null; then \
			if diff -u "$(TEST_TYPES_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(TYPES_INVALID_TESTS)) invalid typechecking tests:"; \
	for t in $(TYPES_INVALID_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_TYPES_INVALID_DIR)/$$t.out"; \
		flags_file="$(TEST_TYPES_INVALID_DIR)/$$t.flags"; \
		flags=""; \
		if [ -f "$$flags_file" ]; then flags="$$(cat "$$flags_file")"; fi; \
		if $(TEST_EXEC) -types $$flags "$(TEST_TYPES_INVALID_DIR)/$$t.c" > "$$out" 2>&1; then \
			echo "$$RED FAIL $$NC"; \
		else \
			if [ -f "$(TEST_TYPES_INVALID_DIR)/$$t.ok" ]; then \
				if diff -u "$(TEST_TYPES_INVALID_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
					echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
				else \
					echo "$$RED FAIL $$NC"; \
				fi; \
			else \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			fi; \
		fi; \
	done; \
	echo "\nRunning $(words $(CFG_TESTS)) CFG tests:"; \
	for t in $(CFG_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_CFG_DIR)/$$t.out"; \
		if $(TEST_EXEC) -cfg "$(TEST_CFG_DIR)/$$t.c" > "$$out" 2>/dev/null; then \
			if diff -u "$(TEST_CFG_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(CALL_GRAPH_TESTS)) call graph tests:"; \
	for t in $(CALL_GRAPH_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_CALL_GRAPH_DIR)/$$t.out"; \
		if $(TEST_EXEC) -cg "$(TEST_CALL_GRAPH_DIR)/$$t.c" > "$$out" 2>/dev/null; then \
			if diff -u "$(TEST_CALL_GRAPH_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(OPT_TESTS)) optimization tests:"; \
	for t in $(OPT_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_OPT_DIR)/$$t.out"; \
		flags_file="$(TEST_OPT_DIR)/$$t.flags"; \
		flags=""; \
		if [ -f "$$flags_file" ]; then flags="$$(cat "$$flags_file")"; fi; \
		if $(TEST_EXEC) -tac -cfg $$flags "$(TEST_OPT_DIR)/$$t.c" > "$$out" 2>/dev/null; then \
			if diff -u "$(TEST_OPT_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(ASSEMBLY_TESTS)) assembly output tests:"; \
	for t in $(ASSEMBLY_TESTS); do \
		printf "%s %-20s " '-' "$$t"; \
		out="$(TEST_ASSEMBLY_DIR)/$$t.out"; \
		flags_file="$(TEST_ASSEMBLY_DIR)/$$t.flags"; \
		flags=""; \
		if [ -f "$$flags_file" ]; then flags="$$(cat "$$flags_file")"; fi; \
		if $(TEST_EXEC) -s $$flags -o "$$out" "$(TEST_ASSEMBLY_DIR)/$$t.c" >/dev/null 2>&1; then \
			if diff -u "$(TEST_ASSEMBLY_DIR)/$$t.ok" "$$out" >/dev/null 2>&1; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning $(words $(TAC_INTERP_TESTS)) TAC interpreter tests:"; \
	for t in $(TAC_INTERP_TESTS); do \
		if $(TAC_INTERP_TEST_EXEC); then \
			echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
		else \
			echo "$$RED FAIL $$NC"; \
		fi; \
	done; \
	echo "\nRunning TAC execution tests in $(words $(EXEC_TEST_MODES)) modes:"; \
	for t in $(TAC_EXEC_TESTS); do \
		for mode in $(EXEC_TEST_MODES); do \
			flags=""; label="$$mode"; \
			if [ "$$mode" = "opt" ]; then flags="$(OPT_TEST_FLAGS)"; label="$$flags"; fi; \
			echo "- $$t ($$label)"; \
			if $(TAC_EXEC_TEST_EXEC) $$flags; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		done; \
	done; \
	echo "\nRunning emulator execution tests in $(words $(EXEC_TEST_MODES)) modes:"; \
	for t in $(EMU_EXEC_TESTS); do \
		for mode in $(EXEC_TEST_MODES); do \
			flags=""; label="$$mode"; \
			if [ "$$mode" = "opt" ]; then flags="$(OPT_TEST_FLAGS)"; label="$$flags"; fi; \
			echo "- $$t ($$label)"; \
			if DIOPTASE_ROOT=$(STACK_ROOT) DIOPTASE_EMULATOR_SIMPLE=$(EMU_EXEC_EMULATOR) DIOPTASE_BCC=$(EMU_EXEC_BCC) DIOPTASE_ASSEMBLER=$(EMU_EXEC_ASSEMBLER) $(EMU_EXEC_TEST_EXEC) $$flags; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		done; \
	done; \
	echo "\nRunning full emulator execution tests in $(words $(EXEC_TEST_MODES)) modes:"; \
	for t in $(EMU_EXEC_FULL_TESTS); do \
		for mode in $(EXEC_TEST_MODES); do \
			flags=""; label="$$mode"; \
			if [ "$$mode" = "opt" ]; then flags="$(OPT_TEST_FLAGS)"; label="$$flags"; fi; \
			echo "- $$t ($$label)"; \
			if DIOPTASE_EMULATOR_FULL=$(EMU_EXEC_FULL_EMULATOR) DIOPTASE_BCC=$(EMU_EXEC_FULL_BCC) DIOPTASE_ASSEMBLER=$(EMU_EXEC_FULL_ASSEMBLER) $(EMU_EXEC_FULL_TEST_EXEC) $$flags; then \
				echo "$$GREEN PASS $$NC"; passed=$$((passed+1)); \
			else \
				echo "$$RED FAIL $$NC"; \
			fi; \
		done; \
	done; \
	echo; \
	echo "Summary: $$passed / $$total tests passed."; \
	test "$$passed" -eq "$$total"
endef

test: TEST_EXEC := $(DEBUG_EXEC)
test: TAC_INTERP_TEST_EXEC := $(TAC_INTERP_TEST_EXEC_DEBUG)
test: TAC_EXEC_TEST_EXEC := $(TAC_EXEC_TEST_EXEC_DEBUG)
test: EMU_EXEC_TEST_EXEC := $(EMU_EXEC_TEST_EXEC_DEBUG)
test: EMU_EXEC_FULL_TEST_EXEC := $(EMU_EXEC_FULL_TEST_EXEC_DEBUG)
test: TAC_EXEC_EMULATOR := $(EMULATOR_SIMPLE_DEBUG)
test: EMU_EXEC_EMULATOR := $(EMULATOR_SIMPLE_DEBUG)
test: EMU_EXEC_BCC := $(DEBUG_EXEC)
test: EMU_EXEC_ASSEMBLER := $(ASSEMBLER_DEBUG)
test: EMU_EXEC_FULL_EMULATOR := $(EMULATOR_FULL_DEBUG)
test: EMU_EXEC_FULL_BCC := $(DEBUG_EXEC)
test: EMU_EXEC_FULL_ASSEMBLER := $(ASSEMBLER_DEBUG)
test: $(DEBUG_EXEC) $(TAC_INTERP_TEST_EXEC_DEBUG) $(TAC_EXEC_TEST_EXEC_DEBUG) $(EMU_EXEC_TEST_EXEC_DEBUG) $(EMU_EXEC_FULL_TEST_EXEC_DEBUG) emulator-debug emulator-full-debug assembler-debug
	$(RUN_TESTS)

test-release: TEST_EXEC := $(RELEASE_EXEC)
test-release: TAC_INTERP_TEST_EXEC := $(TAC_INTERP_TEST_EXEC_RELEASE)
test-release: TAC_EXEC_TEST_EXEC := $(TAC_EXEC_TEST_EXEC_RELEASE)
test-release: EMU_EXEC_TEST_EXEC := $(EMU_EXEC_TEST_EXEC_RELEASE)
test-release: EMU_EXEC_FULL_TEST_EXEC := $(EMU_EXEC_FULL_TEST_EXEC_RELEASE)
test-release: TAC_EXEC_EMULATOR := $(EMULATOR_SIMPLE_RELEASE)
test-release: EMU_EXEC_EMULATOR := $(EMULATOR_SIMPLE_RELEASE)
test-release: EMU_EXEC_BCC := $(RELEASE_EXEC)
test-release: EMU_EXEC_ASSEMBLER := $(ASSEMBLER_RELEASE)
test-release: EMU_EXEC_FULL_EMULATOR := $(EMULATOR_FULL_RELEASE)
test-release: EMU_EXEC_FULL_BCC := $(RELEASE_EXEC)
test-release: EMU_EXEC_FULL_ASSEMBLER := $(ASSEMBLER_RELEASE)
test-release: $(RELEASE_EXEC) $(TAC_INTERP_TEST_EXEC_RELEASE) $(TAC_EXEC_TEST_EXEC_RELEASE) $(EMU_EXEC_TEST_EXEC_RELEASE) $(EMU_EXEC_FULL_TEST_EXEC_RELEASE) emulator-release emulator-full-release assembler-release
	$(RUN_TESTS)

test-wacc-opt: WACC_COMPILER_OPTIONS := -- $(OPT_TEST_FLAGS)
test-wacc-opt: WACC_TEST_MODE := $(OPT_TEST_FLAGS)
test-wacc test-wacc-opt: $(DEBUG_EXEC) emulator-debug assembler-debug
	@echo "\nRunning WACC emulator tests ($(WACC_TEST_MODE)):"; \
	if ! DIOPTASE_WACC_EMULATOR=1 DIOPTASE_ASSEMBLER=$(WACC_EMU_ASSEMBLER) DIOPTASE_EMULATOR_SIMPLE=$(WACC_EMU_EMULATOR) $(WACC_TEST_RUNNER) $(DEBUG_EXEC) --chapter $(WACC_CORE_CHAPTER) $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	for ch in $(WACC_EXTRA_CHAPTERS); do \
		if ! DIOPTASE_WACC_EMULATOR=1 DIOPTASE_ASSEMBLER=$(WACC_EMU_ASSEMBLER) DIOPTASE_EMULATOR_SIMPLE=$(WACC_EMU_EMULATOR) $(WACC_TEST_RUNNER) $(DEBUG_EXEC) --chapter $$ch --latest-only $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	done

# Chapter 19's upstream tests inspect x86 assembly. Check observable behavior
# through the Dioptase emulator when compiler optimizations are enabled.
test-wacc-opt: test-wacc-ch19-opt
test-wacc-ch19-opt: $(DEBUG_EXEC) emulator-debug assembler-debug
	@DIOPTASE_WACC_EMULATOR=1 DIOPTASE_ASSEMBLER=$(WACC_EMU_ASSEMBLER) DIOPTASE_EMULATOR_SIMPLE=$(WACC_EMU_EMULATOR) \
		python3 $(WACC_CH19_RUNTIME) $(DEBUG_EXEC) $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) -- $(OPT_TEST_FLAGS)

test-wacc-release test-wacc-release-opt: WACC_EMU_ASSEMBLER := $(ASSEMBLER_RELEASE)
test-wacc-release test-wacc-release-opt: WACC_EMU_EMULATOR := $(EMULATOR_SIMPLE_RELEASE)
test-wacc-ch19-release-opt: WACC_EMU_ASSEMBLER := $(ASSEMBLER_RELEASE)
test-wacc-ch19-release-opt: WACC_EMU_EMULATOR := $(EMULATOR_SIMPLE_RELEASE)
test-wacc-release-opt: WACC_COMPILER_OPTIONS := -- $(OPT_TEST_FLAGS)
test-wacc-release-opt: WACC_TEST_MODE := release, $(OPT_TEST_FLAGS)
test-wacc-release: WACC_TEST_MODE := release
test-wacc-release test-wacc-release-opt: $(RELEASE_EXEC) emulator-release assembler-release
	@echo "\nRunning WACC emulator tests ($(WACC_TEST_MODE)):"; \
	if ! DIOPTASE_WACC_EMULATOR=1 DIOPTASE_ASSEMBLER=$(WACC_EMU_ASSEMBLER) DIOPTASE_EMULATOR_SIMPLE=$(WACC_EMU_EMULATOR) $(WACC_TEST_RUNNER) $(RELEASE_EXEC) --chapter $(WACC_CORE_CHAPTER) $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	for ch in $(WACC_EXTRA_CHAPTERS); do \
		if ! DIOPTASE_WACC_EMULATOR=1 DIOPTASE_ASSEMBLER=$(WACC_EMU_ASSEMBLER) DIOPTASE_EMULATOR_SIMPLE=$(WACC_EMU_EMULATOR) $(WACC_TEST_RUNNER) $(RELEASE_EXEC) --chapter $$ch --latest-only $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	done

test-wacc-release-opt: test-wacc-ch19-release-opt
test-wacc-ch19-release-opt: $(RELEASE_EXEC) emulator-release assembler-release
	@DIOPTASE_WACC_EMULATOR=1 DIOPTASE_ASSEMBLER=$(WACC_EMU_ASSEMBLER) DIOPTASE_EMULATOR_SIMPLE=$(WACC_EMU_EMULATOR) \
		python3 $(WACC_CH19_RUNTIME) $(RELEASE_EXEC) $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) -- $(OPT_TEST_FLAGS)

test-wacc-kernel-opt: WACC_COMPILER_OPTIONS := -- $(OPT_TEST_FLAGS)
test-wacc-kernel-opt: WACC_TEST_MODE := $(OPT_TEST_FLAGS)
test-wacc-kernel test-wacc-kernel-opt: $(DEBUG_EXEC) emulator-full-debug assembler-debug
	@echo "\nRunning WACC kernel emulator tests ($(WACC_TEST_MODE)):"; \
	if ! DIOPTASE_WACC_EMULATOR=1 DIOPTASE_WACC_KERNEL=1 DIOPTASE_ASSEMBLER=$(WACC_KERNEL_EMU_ASSEMBLER) DIOPTASE_EMULATOR_FULL=$(WACC_KERNEL_EMU_EMULATOR) $(WACC_TEST_RUNNER) $(DEBUG_EXEC) --chapter $(WACC_CORE_CHAPTER) $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	for ch in $(WACC_EXTRA_CHAPTERS); do \
		if ! DIOPTASE_WACC_EMULATOR=1 DIOPTASE_WACC_KERNEL=1 DIOPTASE_ASSEMBLER=$(WACC_KERNEL_EMU_ASSEMBLER) DIOPTASE_EMULATOR_FULL=$(WACC_KERNEL_EMU_EMULATOR) $(WACC_TEST_RUNNER) $(DEBUG_EXEC) --chapter $$ch --latest-only $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	done

test-wacc-kernel-release test-wacc-kernel-release-opt: WACC_KERNEL_EMU_ASSEMBLER := $(ASSEMBLER_RELEASE)
test-wacc-kernel-release test-wacc-kernel-release-opt: WACC_KERNEL_EMU_EMULATOR := $(EMULATOR_FULL_RELEASE)
test-wacc-kernel-release-opt: WACC_COMPILER_OPTIONS := -- $(OPT_TEST_FLAGS)
test-wacc-kernel-release-opt: WACC_TEST_MODE := release, $(OPT_TEST_FLAGS)
test-wacc-kernel-release: WACC_TEST_MODE := release
test-wacc-kernel-release test-wacc-kernel-release-opt: $(RELEASE_EXEC) emulator-full-release assembler-release
	@echo "\nRunning WACC kernel emulator tests ($(WACC_TEST_MODE)):"; \
	if ! DIOPTASE_WACC_EMULATOR=1 DIOPTASE_WACC_KERNEL=1 DIOPTASE_ASSEMBLER=$(WACC_KERNEL_EMU_ASSEMBLER) DIOPTASE_EMULATOR_FULL=$(WACC_KERNEL_EMU_EMULATOR) $(WACC_TEST_RUNNER) $(RELEASE_EXEC) --chapter $(WACC_CORE_CHAPTER) $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	for ch in $(WACC_EXTRA_CHAPTERS); do \
		if ! DIOPTASE_WACC_EMULATOR=1 DIOPTASE_WACC_KERNEL=1 DIOPTASE_ASSEMBLER=$(WACC_KERNEL_EMU_ASSEMBLER) DIOPTASE_EMULATOR_FULL=$(WACC_KERNEL_EMU_EMULATOR) $(WACC_TEST_RUNNER) $(RELEASE_EXEC) --chapter $$ch --latest-only $(WACC_EXTRA_CREDIT) $(WACC_EMU_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	done

test-tac-wacc-opt: WACC_COMPILER_OPTIONS := -- $(OPT_TEST_FLAGS)
test-tac-wacc-opt: WACC_TEST_MODE := $(OPT_TEST_FLAGS)
test-tac-wacc test-tac-wacc-opt: $(DEBUG_EXEC)
	@chmod +x $(WACC_TAC_WRAPPER)
	@echo "\nRunning WACC TAC interpreter tests ($(WACC_TEST_MODE)):"; \
	if ! DIOPTASE_BCC=$(DEBUG_EXEC) DIOPTASE_TACC_GCC_RUNTIME=1 $(WACC_TEST_RUNNER) $(WACC_TAC_WRAPPER) --chapter $(WACC_CORE_CHAPTER) $(WACC_EXTRA_CREDIT) $(WACC_TAC_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	for ch in $(WACC_EXTRA_CHAPTERS); do \
		if ! DIOPTASE_BCC=$(DEBUG_EXEC) DIOPTASE_TACC_GCC_RUNTIME=1 $(WACC_TEST_RUNNER) $(WACC_TAC_WRAPPER) --chapter $$ch --latest-only $(WACC_EXTRA_CREDIT) $(WACC_TAC_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	done

test-tac-wacc-release-opt: WACC_COMPILER_OPTIONS := -- $(OPT_TEST_FLAGS)
test-tac-wacc-release-opt: WACC_TEST_MODE := release, $(OPT_TEST_FLAGS)
test-tac-wacc-release: WACC_TEST_MODE := release
test-tac-wacc-release test-tac-wacc-release-opt: $(RELEASE_EXEC)
	@chmod +x $(WACC_TAC_WRAPPER)
	@echo "\nRunning WACC TAC interpreter tests ($(WACC_TEST_MODE)):"; \
	if ! DIOPTASE_BCC=$(RELEASE_EXEC) DIOPTASE_TACC_GCC_RUNTIME=1 $(WACC_TEST_RUNNER) $(WACC_TAC_WRAPPER) --chapter $(WACC_CORE_CHAPTER) $(WACC_EXTRA_CREDIT) $(WACC_TAC_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	for ch in $(WACC_EXTRA_CHAPTERS); do \
		if ! DIOPTASE_BCC=$(RELEASE_EXEC) DIOPTASE_TACC_GCC_RUNTIME=1 $(WACC_TEST_RUNNER) $(WACC_TAC_WRAPPER) --chapter $$ch --latest-only $(WACC_EXTRA_CREDIT) $(WACC_TAC_SKIP_ARGS) $(WACC_ERROR_CODE_ARGS) $(WACC_ARGS) $(WACC_COMPILER_OPTIONS); then exit 1; fi; \
	done

# TAC interpreter test build rules
$(TAC_INTERP_TEST_OBJ_DEBUG): $(TAC_INTERP_TEST_SRC) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

$(TAC_INTERP_TEST_OBJ_RELEASE): $(TAC_INTERP_TEST_SRC) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

$(TAC_INTERP_TEST_EXEC_DEBUG): $(TAC_INTERP_TEST_OBJ_DEBUG) $(DEBUG_OBJFILES_NO_MAIN) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(LDFLAGS_DEBUG) -o $@ $(TAC_INTERP_TEST_OBJ_DEBUG) $(DEBUG_OBJFILES_NO_MAIN)

$(TAC_INTERP_TEST_EXEC_RELEASE): $(TAC_INTERP_TEST_OBJ_RELEASE) $(RELEASE_OBJFILES_NO_MAIN) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(LDFLAGS_RELEASE) -o $@ $(TAC_INTERP_TEST_OBJ_RELEASE) $(RELEASE_OBJFILES_NO_MAIN)

# TAC execution test build rules
$(TAC_EXEC_TEST_OBJ_DEBUG): $(TAC_EXEC_TEST_SRC) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

$(TAC_EXEC_TEST_OBJ_RELEASE): $(TAC_EXEC_TEST_SRC) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

$(TAC_EXEC_TEST_EXEC_DEBUG): $(TAC_EXEC_TEST_OBJ_DEBUG) $(DEBUG_OBJFILES_NO_MAIN) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(LDFLAGS_DEBUG) -o $@ $(TAC_EXEC_TEST_OBJ_DEBUG) $(DEBUG_OBJFILES_NO_MAIN)

$(TAC_EXEC_TEST_EXEC_RELEASE): $(TAC_EXEC_TEST_OBJ_RELEASE) $(RELEASE_OBJFILES_NO_MAIN) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(LDFLAGS_RELEASE) -o $@ $(TAC_EXEC_TEST_OBJ_RELEASE) $(RELEASE_OBJFILES_NO_MAIN)

# Emulator execution test build rules
$(EMU_EXEC_TEST_OBJ_DEBUG): $(EMU_EXEC_TEST_SRC) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

$(EMU_EXEC_TEST_OBJ_RELEASE): $(EMU_EXEC_TEST_SRC) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

$(EMU_EXEC_TEST_EXEC_DEBUG): $(EMU_EXEC_TEST_OBJ_DEBUG) $(DEBUG_OBJFILES_NO_MAIN) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(LDFLAGS_DEBUG) -o $@ $(EMU_EXEC_TEST_OBJ_DEBUG) $(DEBUG_OBJFILES_NO_MAIN)

$(EMU_EXEC_TEST_EXEC_RELEASE): $(EMU_EXEC_TEST_OBJ_RELEASE) $(RELEASE_OBJFILES_NO_MAIN) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(LDFLAGS_RELEASE) -o $@ $(EMU_EXEC_TEST_OBJ_RELEASE) $(RELEASE_OBJFILES_NO_MAIN)

# Full emulator execution test build rules
$(EMU_EXEC_FULL_TEST_OBJ_DEBUG): $(EMU_EXEC_FULL_TEST_SRC) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

$(EMU_EXEC_FULL_TEST_OBJ_RELEASE): $(EMU_EXEC_FULL_TEST_SRC) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(DEPFLAGS) -I$(SRC_DIR) -c $< -o $@

$(EMU_EXEC_FULL_TEST_EXEC_DEBUG): $(EMU_EXEC_FULL_TEST_OBJ_DEBUG) $(DEBUG_OBJFILES_NO_MAIN) | dirs-debug
	$(CC) $(CFLAGS_DEBUG) $(LDFLAGS_DEBUG) -o $@ $(EMU_EXEC_FULL_TEST_OBJ_DEBUG) $(DEBUG_OBJFILES_NO_MAIN)

$(EMU_EXEC_FULL_TEST_EXEC_RELEASE): $(EMU_EXEC_FULL_TEST_OBJ_RELEASE) $(RELEASE_OBJFILES_NO_MAIN) | dirs-release
	$(CC) $(CFLAGS_RELEASE) $(LDFLAGS_RELEASE) -o $@ $(EMU_EXEC_FULL_TEST_OBJ_RELEASE) $(RELEASE_OBJFILES_NO_MAIN)

-include $(wildcard $(DEBUG_OBJ_DIR)/*.d) $(wildcard $(RELEASE_OBJ_DIR)/*.d)

# Phony targets
.PHONY: all debug release clean purge test test-release test-wacc test-wacc-opt \
	test-wacc-ch19-opt test-wacc-ch19-release-opt \
	test-wacc-release test-wacc-release-opt test-wacc-kernel test-wacc-kernel-opt \
	test-wacc-kernel-release test-wacc-kernel-release-opt test-tac-wacc \
	test-tac-wacc-opt test-tac-wacc-release test-tac-wacc-release-opt \
	emulator-debug emulator-release emulator-full-debug emulator-full-release \
	assembler-debug assembler-release
