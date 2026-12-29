DEVKITPRO ?= /opt/devkitpro
export DEVKITPRO
SDK := $(DEVKITPRO)/libounce
CC := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-gcc
ELF2NSO := $(DEVKITPRO)/tools/bin/elf2nso
.DEFAULT_GOAL := all
include $(SDK)/switch2_cpu.mk

# A copy of sw2-notify-lib da652e7, without its examples and tests.
include third_party/sw2-notify-lib/notify.mk

# libkaihen must provide pluginServiceAcceptExit, which 20261201.1 lacks.
PORTLIB := $(DEVKITPRO)/portlibs/switch2
PLUGIN_LIB := $(PORTLIB)/lib/libkaihen_plugin.a

CFLAGS := $(SWITCH2_CPU) -mtp=soft -fPIE -O2 -Wall -Wextra -Werror \
          -ffunction-sections -fdata-sections -D__SWITCH__ -D__SWITCH2__ \
          -Isrc -Ithird_party/ouncedvr -I$(SDK)/include -I$(PORTLIB)/include \
          $(SW2NOTIFY_CFLAGS)

# HEN needs the folder and the NSO to share this name. The logger also reads it
# from the binary: logs go to /switch/$(NAME)/logs/.
NAME := kaihen-remote-devtools
SHARED_SOURCES := src/server.c src/connection.c src/http.c src/inventory.c src/files.c \
                  src/actions.c src/sw2log.c
SOURCES := src/main.c src/platform_nx.c src/capture_nx.c src/encode_jpeg.c \
           src/notifications_nx.c $(SHARED_SOURCES)
ICON := assets/lulu-40x40.rgba
LIBS := $(SW2NOTIFY_LIB) $(PLUGIN_LIB) -L$(SDK)/lib -lounce_core -lm
HEADERS := $(wildcard src/*.h)
PLUGIN := build/kaihen/plugins/$(NAME)/$(NAME).nso

PROBE := vi2-video
VIDEO_SOURCES := src/video_probe.c src/video_sender.c
PROBE_SOURCES := $(SOURCES) $(VIDEO_SOURCES)
PROBE_FLAGS := $(CFLAGS) -DVI2_PROBE
PROBE_NSO := build/probe/kaihen/plugins/$(PROBE)/$(PROBE).nso

.PHONY: all clean check test probe
.DELETE_ON_ERROR:

all: $(PLUGIN)

check:
	$(CC) $(CFLAGS) -fsyntax-only $(SOURCES)
	$(CC) $(PROBE_FLAGS) -fsyntax-only $(PROBE_SOURCES)

# Keep the experimental plugin out of the release SD tree.
probe: $(PROBE_NSO)

build/probe/$(PROBE).elf: $(PROBE_SOURCES) $(HEADERS) third_party/ouncedvr/nv12_jpeg.h $(ICON) \
    $(SW2NOTIFY_LIB) $(SW2NOTIFY_HEADERS) $(PLUGIN_LIB) Makefile
	mkdir -p $(@D)
	$(CC) $(PROBE_FLAGS) -specs=$(SDK)/switch.specs -Wl,--nx-module-name=$(PROBE) \
	    $(PROBE_SOURCES) $(LIBS) -o $@

$(PROBE_NSO): build/probe/$(PROBE).elf
	mkdir -p $(@D)
	$(ELF2NSO) $< $@

# The server runs on the PC with a simulated inventory, for the CLI's tests.
HOST_CC ?= cc
HOST_SERVER := build/host/server
HOST_SOURCES := tests/host_main.c $(SHARED_SOURCES)

$(HOST_SERVER): $(HOST_SOURCES) $(HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -D_GNU_SOURCE -g -O1 -Wall -Wextra -Werror \
	    -fsanitize=address,undefined -Isrc \
	    $(HOST_SOURCES) -o $@

build/host/test-jpeg: tests/jpeg.c src/encode_jpeg.c src/encode_jpeg.h third_party/ouncedvr/nv12_jpeg.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
	    -Isrc -Ithird_party/ouncedvr tests/jpeg.c src/encode_jpeg.c -o $@

build/host/video-probe: $(HOST_SOURCES) $(VIDEO_SOURCES) src/encode_jpeg.c tests/video_probe.c $(HEADERS) third_party/ouncedvr/nv12_jpeg.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -D_GNU_SOURCE -DVI2_PROBE -g -O2 -Wall -Wextra -Werror \
	    -fsanitize=address,undefined -Isrc -Ithird_party/ouncedvr \
	    -pthread $(HOST_SOURCES) $(VIDEO_SOURCES) src/encode_jpeg.c tests/video_probe.c -o $@

build/host/test-video-sender: tests/video_sender.c src/video_sender.c src/connection.c src/sw2log.c $(HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -std=c11 -g -O1 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
	    -Isrc tests/video_sender.c src/video_sender.c src/connection.c src/sw2log.c -o $@

test: $(HOST_SERVER) build/host/test-jpeg build/host/test-video-sender
	build/host/test-jpeg
	build/host/test-video-sender
	cd cli && HOST_SERVER=$(abspath $(HOST_SERVER)) npm test

build/$(NAME).elf: $(SOURCES) $(HEADERS) third_party/ouncedvr/nv12_jpeg.h $(ICON) \
    $(SW2NOTIFY_LIB) $(SW2NOTIFY_HEADERS) $(PLUGIN_LIB) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) -specs=$(SDK)/switch.specs -Wl,--nx-module-name=$(NAME) \
	    $(SOURCES) $(LIBS) -o $@

$(PLUGIN): build/$(NAME).elf
	mkdir -p $(@D)
	$(ELF2NSO) $< $@

clean:
	rm -rf build $(SW2NOTIFY_DIR)/build
