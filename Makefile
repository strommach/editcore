CC      ?= cc
AR      ?= ar
UNAME_S := $(shell uname -s)

WARN_FLAGS := -Wall -Wextra -Werror -Wshadow -Wconversion -Wstrict-prototypes -Wmissing-prototypes
CFLAGS_BASE := -std=c99 -pedantic $(WARN_FLAGS) -Iinclude -Isrc
CFLAGS_OPT  := -O2 -DNDEBUG
CFLAGS_DBG  := -O1 -g
CFLAGS_SAN  := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer

BUILD_DIR := build
OBJ_DIR   := $(BUILD_DIR)/obj
SAN_DIR   := $(BUILD_DIR)/san

LIB_SRCS := $(wildcard src/*.c)
LIB_OBJS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(LIB_SRCS))
SAN_OBJS := $(patsubst src/%.c,$(SAN_DIR)/%.o,$(LIB_SRCS))
LIB_OUT  := $(BUILD_DIR)/libeditcore.a
SAN_LIB  := $(SAN_DIR)/libeditcore.a

TEST_SRCS := $(wildcard tests/test_*.c)
TEST_BINS := $(patsubst tests/%.c,$(BUILD_DIR)/%,$(TEST_SRCS))
SAN_BINS  := $(patsubst tests/%.c,$(SAN_DIR)/%,$(TEST_SRCS))
TEST_HELPERS := $(wildcard tests/helper_*.c)

BENCH_SRCS := $(wildcard bench/bench_*.c)
BENCH_BINS := $(patsubst bench/%.c,$(BUILD_DIR)/%,$(BENCH_SRCS))

ifeq ($(UNAME_S),Darwin)
LUA_SO_FLAGS := -bundle -undefined dynamic_lookup
LUA_SO_EXT   := so
else
LUA_SO_FLAGS := -shared -fPIC
LUA_SO_EXT   := so
endif

LUA_PC     := $(shell pkg-config --exists luajit && echo luajit || (pkg-config --exists lua && echo lua || echo ""))
LUA_CFLAGS := $(if $(LUA_PC),$(shell pkg-config --cflags $(LUA_PC)),)
LUA_BIN    := $(shell command -v luajit || command -v lua)

.PHONY: all lib test san bench lua clean

all: lib

$(OBJ_DIR) $(SAN_DIR):
	@mkdir -p $@

$(OBJ_DIR)/%.o: src/%.c include/editcore.h src/ec_internal.h | $(OBJ_DIR)
	$(CC) $(CFLAGS_BASE) $(CFLAGS_OPT) -fPIC -c $< -o $@

$(SAN_DIR)/%.o: src/%.c include/editcore.h src/ec_internal.h | $(SAN_DIR)
	$(CC) $(CFLAGS_BASE) $(CFLAGS_SAN) -c $< -o $@

lib: $(LIB_OUT)

$(LIB_OUT): $(LIB_OBJS) | $(OBJ_DIR)
	@if [ -n "$(LIB_OBJS)" ]; then $(AR) rcs $@ $(LIB_OBJS); fi

$(SAN_LIB): $(SAN_OBJS) | $(SAN_DIR)
	@if [ -n "$(SAN_OBJS)" ]; then $(AR) rcs $@ $(SAN_OBJS); fi

$(BUILD_DIR)/test_%: tests/test_%.c $(TEST_HELPERS) $(LIB_OUT) | $(OBJ_DIR)
	$(CC) $(CFLAGS_BASE) $(CFLAGS_DBG) -Itests $< $(TEST_HELPERS) $(LIB_OUT) -o $@

$(SAN_DIR)/test_%: tests/test_%.c $(TEST_HELPERS) $(SAN_LIB) | $(SAN_DIR)
	$(CC) $(CFLAGS_BASE) $(CFLAGS_SAN) -Itests $< $(TEST_HELPERS) $(SAN_LIB) -o $@

test: $(TEST_BINS)
	@for bin in $(TEST_BINS); do \
		echo "Running $$bin..."; \
		./$$bin || exit 1; \
	done

san: $(SAN_BINS)
	@for bin in $(SAN_BINS); do \
		echo "Running (san) $$bin..."; \
		./$$bin || exit 1; \
	done

$(BUILD_DIR)/bench_%: bench/bench_%.c $(LIB_OUT) | $(OBJ_DIR)
	$(CC) $(CFLAGS_BASE) $(CFLAGS_OPT) $< $(LIB_OUT) -o $@

bench: $(BENCH_BINS)
	@for bin in $(BENCH_BINS); do \
		echo "Running $$bin..."; \
		./$$bin || exit 1; \
	done

lua: $(LIB_OUT)
	@if [ -f bindings/lua/ec_lua.c ]; then \
		$(CC) $(CFLAGS_BASE) $(CFLAGS_OPT) -fPIC $(LUA_CFLAGS) $(LUA_SO_FLAGS) \
			bindings/lua/ec_lua.c $(LIB_OUT) -o $(BUILD_DIR)/editcore.$(LUA_SO_EXT) && \
		LUA_CPATH="$(BUILD_DIR)/?.$(LUA_SO_EXT);;" $(LUA_BIN) bindings/lua/test_editcore.lua; \
	else \
		echo "Lua bindings not yet present."; \
	fi

clean:
	rm -rf $(BUILD_DIR)
