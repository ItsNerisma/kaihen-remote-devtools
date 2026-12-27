DEVKITPRO ?= /opt/devkitpro
export DEVKITPRO
SDK := $(DEVKITPRO)/libounce
CC := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-gcc
ELF2NSO := $(DEVKITPRO)/tools/bin/elf2nso
.DEFAULT_GOAL := all
include $(SDK)/switch2_cpu.mk

# libkaihen must provide pluginServiceAcceptExit, which 20261201.1 lacks.
PORTLIB := $(DEVKITPRO)/portlibs/switch2
PLUGIN_LIB := $(PORTLIB)/lib/libkaihen_plugin.a

CFLAGS := $(SWITCH2_CPU) -mtp=soft -fPIE -O2 -Wall -Wextra -Werror \
          -ffunction-sections -fdata-sections -D__SWITCH__ -D__SWITCH2__ \
          -Isrc -I$(SDK)/include -I$(PORTLIB)/include

# HEN needs the folder and the NSO to share this name. The logger also reads it
# from the binary: logs go to /switch/$(NAME)/logs/.
NAME := kaihen-remote-devtools
SHARED_SOURCES := src/server.c src/connection.c src/http.c src/inventory.c src/files.c \
                  src/actions.c src/sw2log.c
SOURCES := src/main.c src/platform_nx.c $(SHARED_SOURCES)
HEADERS := $(wildcard src/*.h)
PLUGIN := build/kaihen/plugins/$(NAME)/$(NAME).nso

.PHONY: all clean check test
.DELETE_ON_ERROR:

all: $(PLUGIN)

check:
	$(CC) $(CFLAGS) -fsyntax-only $(SOURCES)

# The server runs on the PC with a simulated inventory, for the CLI's tests.
HOST_CC ?= cc
HOST_SERVER := build/host/server
HOST_SOURCES := tests/host_main.c $(SHARED_SOURCES)

$(HOST_SERVER): $(HOST_SOURCES) $(HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -D_GNU_SOURCE -g -O1 -Wall -Wextra -Werror \
	    -fsanitize=address,undefined -Isrc \
	    $(HOST_SOURCES) -o $@

test: $(HOST_SERVER)
	cd cli && HOST_SERVER=$(abspath $(HOST_SERVER)) npm test

build/$(NAME).elf: $(SOURCES) $(HEADERS) $(PLUGIN_LIB) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) -specs=$(SDK)/switch.specs -Wl,--nx-module-name=$(NAME) \
	    $(SOURCES) $(PLUGIN_LIB) -L$(SDK)/lib -lounce_core -o $@

$(PLUGIN): build/$(NAME).elf
	mkdir -p $(@D)
	$(ELF2NSO) $< $@

clean:
	rm -rf build
