# Rail Programming Language

.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
.SUFFIXES:

PROJECT_NAME := railc
LSP_NAME := rail-lsp

BUILD ?= release
NO_WARNINGS ?= 0
V ?= 0

CXX ?= clang++
AR ?= ar
STRIP ?= strip
INSTALL ?= install
SUDO ?= sudo

PREFIX ?= /usr
BINDIR ?= $(PREFIX)/bin

RAIL_HOME ?= $(HOME)/.rail
RAIL_LSP_DIR ?= $(RAIL_HOME)/lsp

LLVM_DIR ?= ./vendor/LLVM-22.1.1
LLVM_CONFIG := $(LLVM_DIR)/bin/llvm-config

BUILD_ROOT := build/$(BUILD)
OBJ_DIR := $(BUILD_ROOT)/obj
BIN_DIR := $(BUILD_ROOT)/bin
LIB_DIR := $(BUILD_ROOT)/lib

BINARY := $(BIN_DIR)/$(PROJECT_NAME)
LSP_BINARY := $(BIN_DIR)/$(LSP_NAME)

CORE_LIB := $(LIB_DIR)/librail-core.a
JSONRPC_LIB := $(LIB_DIR)/librail-jsonrpc.a
LSP_LIB := $(LIB_DIR)/librail-lsp.a

SRC_ROOT := src
COMPILER_ENTRY := $(SRC_ROOT)/main.cpp
LSP_ENTRY := $(SRC_ROOT)/lsp/main.cpp

ALL_SRC := $(sort $(shell find $(SRC_ROOT) -type f -name '*.cpp' 2>/dev/null))
JSONRPC_SRC := $(sort $(shell find $(SRC_ROOT)/jsonrpc -type f -name '*.cpp' 2>/dev/null))
LSP_ALL_SRC := $(sort $(shell find $(SRC_ROOT)/lsp -type f -name '*.cpp' 2>/dev/null))

CORE_SRC := $(filter-out $(COMPILER_ENTRY) $(JSONRPC_SRC) $(LSP_ALL_SRC),$(ALL_SRC))
LSP_IMPL_SRC := $(filter-out $(LSP_ENTRY),$(LSP_ALL_SRC))

map_obj = $(patsubst $(SRC_ROOT)/%.cpp,$(OBJ_DIR)/%.o,$(1))

COMPILER_ENTRY_OBJ := $(call map_obj,$(COMPILER_ENTRY))
CORE_OBJ := $(call map_obj,$(CORE_SRC))
JSONRPC_OBJ := $(call map_obj,$(JSONRPC_SRC))
LSP_CORE_OBJ := $(call map_obj,$(LSP_IMPL_SRC))
LSP_ENTRY_OBJ := $(call map_obj,$(LSP_ENTRY))

ALL_OBJ := $(sort $(COMPILER_ENTRY_OBJ) $(CORE_OBJ) $(JSONRPC_OBJ) $(LSP_CORE_OBJ) $(LSP_ENTRY_OBJ))
DEPFILES := $(ALL_OBJ:.o=.d)

ifeq ($(BUILD),debug)
OPT_FLAGS := -O0 -g3 -fno-omit-frame-pointer
CPP_DEFS := -DDEBUG
DEFAULT_STRIP := 0
STRIP_FLAGS := --strip-debug
else
OPT_FLAGS := -O2
CPP_DEFS := -DNDEBUG
DEFAULT_STRIP := 1
STRIP_FLAGS := --strip-all
endif

DO_STRIP ?= $(DEFAULT_STRIP)

ifeq ($(NO_WARNINGS),1)
WARN_FLAGS := -w
else
WARN_FLAGS := -Wall -Wextra -Wpedantic
endif

ifeq ($(V),1)
Q :=
else
Q := @
endif

ZLIB_STATIC := $(shell \
	for f in /usr/local/lib/libz.a /usr/lib/libz.a; do \
		[ -f $$f ] && echo $$f && exit 0; \
	done; \
	echo "" \
)

LLVM_CXXFLAGS = $(filter-out -fno-rtti -fno-exceptions -std=% -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wundef -Wnon-virtual-dtor,$(shell $(LLVM_CONFIG) --cxxflags))
LLVM_LINK_RAW = $(shell $(LLVM_CONFIG) --ldflags --libs --system-libs --link-static)
LLVM_LINK = $(filter-out -lm -lz -lzstd,$(LLVM_LINK_RAW))

ZSTD_PATH ?= ./vendor/zstd/lib/libzstd.a

CPPFLAGS := -Iinclude -I$(LLVM_DIR)/include $(CPP_DEFS)
CXXFLAGS := -std=c++20 $(OPT_FLAGS) $(WARN_FLAGS) $(LLVM_CXXFLAGS) -fexceptions -frtti -w
DEPFLAGS := -MMD -MP

LDFLAGS := -static-libstdc++ -static-libgcc -L/usr/local/lib -L/usr/lib

ifeq ($(ZLIB_STATIC),)
ZLIB_LINK := -lz
else
ZLIB_LINK := -Wl,-Bstatic -lz -Wl,-Bdynamic
endif

LDLIBS := $(LLVM_LINK) \
          -Wl,-Bstatic -lm -Wl,-Bdynamic \
          $(ZLIB_LINK) \
		  $(ZSTD_PATH)

ARFLAGS := rcs

.PHONY: all build compiler lsp clean rebuild setup-llvm ensure-llvm setup-zlib ensure-zlib install install-bin install-lsp dirs

all: build

build: ensure-llvm ensure-zlib dirs $(CORE_LIB) $(JSONRPC_LIB) $(LSP_LIB) $(BINARY) $(LSP_BINARY)

compiler: build
lsp: build

dirs:
	$(Q)mkdir -p "$(OBJ_DIR)" "$(BIN_DIR)" "$(LIB_DIR)"

setup-llvm:
	@chmod +x ./setup/llvm.sh
	@./setup/llvm.sh

ensure-llvm:
	@if [ ! -x "$(LLVM_CONFIG)" ]; then \
		printf "[setup] LLVM not found. Download now? [Y/n] "; \
		read ans; \
		if [ "$$ans" != "n" ] && [ "$$ans" != "N" ]; then \
			$(MAKE) setup-llvm; \
		else \
			echo "[error] LLVM required"; \
			exit 1; \
		fi \
	fi

setup-zlib:
	@echo "[setup] building zlib-ng..."
	@chmod +x ./setup/zlib.sh
	@./setup/zlib.sh

ensure-zlib:
	@if [ -z "$(ZLIB_STATIC)" ]; then \
		echo "[zlib] not found, installing..."; \
		$(MAKE) setup-zlib; \
		echo "[zlib] installed, restarting build..."; \
		$(MAKE) $(MAKECMDGOALS); \
		exit 0; \
	else \
		echo "[zlib] found"; \
	fi

$(CORE_LIB): $(CORE_OBJ)
	@echo "[ar] $@"
	$(Q)mkdir -p $(dir $@)
	$(Q)$(AR) $(ARFLAGS) $@ $^

$(JSONRPC_LIB): $(JSONRPC_OBJ)
	@echo "[ar] $@"
	$(Q)mkdir -p $(dir $@)
	$(Q)$(AR) $(ARFLAGS) $@ $^

$(LSP_LIB): $(LSP_CORE_OBJ)
	@echo "[ar] $@"
	$(Q)mkdir -p $(dir $@)
	$(Q)$(AR) $(ARFLAGS) $@ $^

$(BINARY): $(COMPILER_ENTRY_OBJ) $(CORE_LIB)
	@echo "[ld] $@"
	$(Q)$(CXX) $^ -o $@ $(LDFLAGS) $(LDLIBS)
	$(Q)if [ "$(DO_STRIP)" = "1" ]; then $(STRIP) $(STRIP_FLAGS) "$@"; fi

$(LSP_BINARY): $(LSP_ENTRY_OBJ) $(LSP_LIB) $(JSONRPC_LIB) $(CORE_LIB)
	@echo "[ld] $@"
	$(Q)$(CXX) $^ -o $@ $(LDFLAGS) -Wl,--start-group $(LDLIBS) -Wl,--end-group
	$(Q)if [ "$(DO_STRIP)" = "1" ]; then $(STRIP) $(STRIP_FLAGS) "$@"; fi

$(OBJ_DIR)/%.o: $(SRC_ROOT)/%.cpp
	@echo "[cxx] $<"
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

clean:
	rm -rf build

rebuild: clean build

install: install-bin install-lsp

install-bin:
	$(SUDO) $(INSTALL) -d $(BINDIR)
	$(SUDO) $(INSTALL) -m 755 $(BINARY) $(BINDIR)/$(PROJECT_NAME)

install-lsp:
	$(INSTALL) -d $(RAIL_LSP_DIR)
	$(INSTALL) -m 755 $(LSP_BINARY) $(RAIL_LSP_DIR)/$(LSP_NAME)

-include $(DEPFILES)