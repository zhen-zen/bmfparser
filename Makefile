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
SAN_FLAGS     := -fsanitize=address,undefined -fno-omit-frame-pointer -g -O1

BUILD_DIR := build
CORE_OBJS := $(BUILD_DIR)/bmfdec.o $(BUILD_DIR)/bmf_codec.o
LIB_CORE  := $(BUILD_DIR)/libbmfcore.a
TEST_BIN  := $(BUILD_DIR)/test_codec

.PHONY: all test clean

all: $(LIB_CORE)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/bmfdec.o: src/bmfdec.c | $(BUILD_DIR)
	$(CC) $(CORE_CFLAGS) -c $< -o $@

$(BUILD_DIR)/bmf_codec.o: src/bmf_codec.cpp include/bmfparser/bmf_codec.hpp | $(BUILD_DIR)
	$(CXX) $(CORE_CXXFLAGS) -c $< -o $@

$(LIB_CORE): $(CORE_OBJS)
	$(AR) rcs $@ $^

$(TEST_BIN): src/bmfdec.c src/bmf_codec.cpp tests/test_codec.cpp include/bmfparser/bmf_codec.hpp | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c src/bmfdec.c -o $(BUILD_DIR)/bmfdec_san.o
	$(CXX) -std=c++14 -fno-exceptions -fno-rtti -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c src/bmf_codec.cpp -o $(BUILD_DIR)/bmf_codec_san.o
	$(CXX) -std=c++14 -Wall -Wextra -Werror $(SAN_FLAGS) -Iinclude $(SYSROOT_FLAG) -c tests/test_codec.cpp -o $(BUILD_DIR)/test_codec.o
	$(CXX) $(SAN_FLAGS) $(SYSROOT_FLAG) $(BUILD_DIR)/bmfdec_san.o $(BUILD_DIR)/bmf_codec_san.o $(BUILD_DIR)/test_codec.o -o $@

test: $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf $(BUILD_DIR)
