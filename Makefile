UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  ifeq ($(SDKROOT),)
    SDKROOT := $(shell xcrun -sdk macosx --show-sdk-path 2>/dev/null)
    export SDKROOT
  endif
  SYSROOT_FLAG := $(if $(SDKROOT),-isysroot $(SDKROOT),)
else
  SYSROOT_FLAG :=
endif

CC      ?= cc
CXX     ?= c++
AR      ?= ar

CORE_CFLAGS   := -std=c11 -Wall -Wextra -Werror -O2 -Iinclude $(SYSROOT_FLAG)
CORE_CXXFLAGS := -std=c++14 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -O2 -Iinclude $(SYSROOT_FLAG)
USER_CXXFLAGS := -std=c++14 -Wall -Wextra -Werror -O2 -Iinclude $(SYSROOT_FLAG)
SAN_FLAGS     := -fsanitize=address,undefined -fno-omit-frame-pointer -g -O1

BUILD_DIR     := build
CORE_OBJS     := $(BUILD_DIR)/bmfdec.o $(BUILD_DIR)/bmf_codec.o $(BUILD_DIR)/bmf_core.o
EMIT_OBJS     := $(BUILD_DIR)/bmf_emit_ast.o $(BUILD_DIR)/bmf_emit_mof.o $(BUILD_DIR)/bmf_emit_json.o
LIB_CORE      := $(BUILD_DIR)/libbmfcore.a
CLI_BIN       := $(BUILD_DIR)/bmfparser

CORE_SAN_OBJS := $(BUILD_DIR)/bmfdec_san.o $(BUILD_DIR)/bmf_codec_san.o $(BUILD_DIR)/bmf_core_san.o
EMIT_SAN_OBJS := $(BUILD_DIR)/bmf_emit_ast_san.o $(BUILD_DIR)/bmf_emit_mof_san.o $(BUILD_DIR)/bmf_emit_json_san.o
CLI_SAN_BIN   := $(BUILD_DIR)/bmfparser_san
TEST_CODEC    := $(BUILD_DIR)/test_codec
TEST_CORE     := $(BUILD_DIR)/test_core
TEST_EMIT     := $(BUILD_DIR)/test_emit

.PHONY: all test clean

all: $(LIB_CORE) $(CLI_BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Release / freestanding objects
$(BUILD_DIR)/bmfdec.o: src/bmfdec.c | $(BUILD_DIR)
	$(CC) $(CORE_CFLAGS) -c $< -o $@

$(BUILD_DIR)/bmf_codec.o: src/bmf_codec.cpp include/bmfparser/bmf_codec.hpp | $(BUILD_DIR)
	$(CXX) $(CORE_CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/bmf_core.o: src/bmf_core.cpp include/bmfparser/bmf_core.hpp include/bmfparser/bmf_codec.hpp | $(BUILD_DIR)
	$(CXX) $(CORE_CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/bmf_emit_ast.o: src/bmf_emit_ast.cpp include/bmfparser/bmf_emit.hpp include/bmfparser/bmf_core.hpp | $(BUILD_DIR)
	$(CXX) $(USER_CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/bmf_emit_mof.o: src/bmf_emit_mof.cpp include/bmfparser/bmf_emit.hpp include/bmfparser/bmf_core.hpp | $(BUILD_DIR)
	$(CXX) $(USER_CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/bmf_emit_json.o: src/bmf_emit_json.cpp include/bmfparser/bmf_emit.hpp include/bmfparser/bmf_core.hpp | $(BUILD_DIR)
	$(CXX) $(USER_CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/cli_main.o: src/cli_main.cpp include/bmfparser/bmf_emit.hpp include/bmfparser/bmf_core.hpp include/bmfparser/bmf_codec.hpp | $(BUILD_DIR)
	$(CXX) $(USER_CXXFLAGS) -c $< -o $@

$(LIB_CORE): $(CORE_OBJS)
	$(AR) rcs $@ $^

$(CLI_BIN): $(LIB_CORE) $(EMIT_OBJS) $(BUILD_DIR)/cli_main.o
	$(CXX) $(SYSROOT_FLAG) $(BUILD_DIR)/cli_main.o $(EMIT_OBJS) $(LIB_CORE) -o $@

# ASan + UBSan objects and test binaries
$(BUILD_DIR)/bmfdec_san.o: src/bmfdec.c | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c $< -o $@

$(BUILD_DIR)/bmf_codec_san.o: src/bmf_codec.cpp include/bmfparser/bmf_codec.hpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -fno-exceptions -fno-rtti -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c $< -o $@

$(BUILD_DIR)/bmf_core_san.o: src/bmf_core.cpp include/bmfparser/bmf_core.hpp include/bmfparser/bmf_codec.hpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -fno-exceptions -fno-rtti -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c $< -o $@

$(BUILD_DIR)/bmf_emit_ast_san.o: src/bmf_emit_ast.cpp include/bmfparser/bmf_emit.hpp include/bmfparser/bmf_core.hpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c $< -o $@

$(BUILD_DIR)/bmf_emit_mof_san.o: src/bmf_emit_mof.cpp include/bmfparser/bmf_emit.hpp include/bmfparser/bmf_core.hpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c $< -o $@

$(BUILD_DIR)/bmf_emit_json_san.o: src/bmf_emit_json.cpp include/bmfparser/bmf_emit.hpp include/bmfparser/bmf_core.hpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c $< -o $@

$(CLI_SAN_BIN): $(CORE_SAN_OBJS) $(EMIT_SAN_OBJS) src/cli_main.cpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c src/cli_main.cpp -o $(BUILD_DIR)/cli_main_san.o
	$(CXX) $(SAN_FLAGS) $(SYSROOT_FLAG) $(CORE_SAN_OBJS) $(EMIT_SAN_OBJS) $(BUILD_DIR)/cli_main_san.o -o $@

$(TEST_CODEC): $(BUILD_DIR)/bmfdec_san.o $(BUILD_DIR)/bmf_codec_san.o tests/test_codec.cpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c tests/test_codec.cpp -o $(BUILD_DIR)/test_codec.o
	$(CXX) $(SAN_FLAGS) $(SYSROOT_FLAG) $(BUILD_DIR)/bmfdec_san.o $(BUILD_DIR)/bmf_codec_san.o $(BUILD_DIR)/test_codec.o -o $@

$(TEST_CORE): $(CORE_SAN_OBJS) $(BUILD_DIR)/bmf_emit_ast_san.o $(BUILD_DIR)/bmf_emit_mof_san.o tests/test_core.cpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c tests/test_core.cpp -o $(BUILD_DIR)/test_core.o
	$(CXX) $(SAN_FLAGS) $(SYSROOT_FLAG) $(CORE_SAN_OBJS) $(BUILD_DIR)/bmf_emit_ast_san.o $(BUILD_DIR)/bmf_emit_mof_san.o $(BUILD_DIR)/test_core.o -o $@

$(TEST_EMIT): $(CORE_SAN_OBJS) $(EMIT_SAN_OBJS) tests/test_emit.cpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c tests/test_emit.cpp -o $(BUILD_DIR)/test_emit.o
	$(CXX) $(SAN_FLAGS) $(SYSROOT_FLAG) $(CORE_SAN_OBJS) $(EMIT_SAN_OBJS) $(BUILD_DIR)/test_emit.o -o $@

test: $(TEST_CODEC) $(TEST_CORE) $(TEST_EMIT) $(CLI_SAN_BIN)
	./$(TEST_CODEC)
	./$(TEST_CORE)
	./$(TEST_EMIT)

clean:
	rm -rf $(BUILD_DIR)
