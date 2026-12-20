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

BUILD_DIR := build
CORE_OBJS := $(BUILD_DIR)/bmfdec.o $(BUILD_DIR)/bmf_codec.o $(BUILD_DIR)/bmf_core.o
LIB_CORE  := $(BUILD_DIR)/libbmfcore.a
TEST_CODEC := $(BUILD_DIR)/test_codec
TEST_CORE  := $(BUILD_DIR)/test_core

.PHONY: all test clean

all: $(LIB_CORE) $(BUILD_DIR)/bmf_emit_ast.o $(BUILD_DIR)/bmf_emit_mof.o

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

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

$(LIB_CORE): $(CORE_OBJS)
	$(AR) rcs $@ $^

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

$(TEST_CODEC): $(BUILD_DIR)/bmfdec_san.o $(BUILD_DIR)/bmf_codec_san.o tests/test_codec.cpp include/bmfparser/bmf_codec.hpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c tests/test_codec.cpp -o $(BUILD_DIR)/test_codec.o
	$(CXX) $(SAN_FLAGS) $(SYSROOT_FLAG) $(BUILD_DIR)/bmfdec_san.o $(BUILD_DIR)/bmf_codec_san.o $(BUILD_DIR)/test_codec.o -o $@

$(TEST_CORE): $(BUILD_DIR)/bmfdec_san.o $(BUILD_DIR)/bmf_codec_san.o $(BUILD_DIR)/bmf_core_san.o $(BUILD_DIR)/bmf_emit_ast_san.o $(BUILD_DIR)/bmf_emit_mof_san.o tests/test_core.cpp | $(BUILD_DIR)
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c tests/test_core.cpp -o $(BUILD_DIR)/test_core.o
	$(CXX) $(SAN_FLAGS) $(SYSROOT_FLAG) $(BUILD_DIR)/bmfdec_san.o $(BUILD_DIR)/bmf_codec_san.o $(BUILD_DIR)/bmf_core_san.o $(BUILD_DIR)/bmf_emit_ast_san.o $(BUILD_DIR)/bmf_emit_mof_san.o $(BUILD_DIR)/test_core.o -o $@

test: $(TEST_CODEC) $(TEST_CORE)
	./$(TEST_CODEC)
	./$(TEST_CORE)

clean:
	rm -rf $(BUILD_DIR)
