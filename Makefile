PS4_HOST ?= ps4
PS4_PORT ?= 9021

# Only include PS4 SDK toolchain when building PS4 targets (not host-only or clean-only invocations).
ifeq ($(MAKECMDGOALS),)
    USE_PS4_SDK := 1
else ifneq ($(filter-out host clean,$(MAKECMDGOALS)),)
    USE_PS4_SDK := 1
endif

ifdef USE_PS4_SDK
ifdef PS4_PAYLOAD_SDK
    include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk
endif
endif

ELF      := OrbisMgr.elf
HOST_BIN := OrbisMgr-host
HOST_CC  ?= /usr/bin/clang

SRCS := \
	backend/src/main.c \
	backend/src/log.c \
	backend/src/thermal.c \
	backend/src/system_info.c \
	backend/src/file_mgr.c \
	backend/src/payloads.c \
	backend/src/pkg_mgr.c \
	backend/src/autosync.c \
	backend/autosync/config.c \
	backend/autosync/http_client.c \
	backend/autosync/sfo.c \
	backend/autosync/archive.c \
	backend/autosync/sha256.c \
	backend/autosync/resign_rules.c \
	backend/src/http_server.c

CFLAGS       += -Wall -Werror -O2 -g -pthread -Ibackend/include -Wno-unused-command-line-argument
ELF_LDFLAGS  := -lSceUserService
HOST_LDFLAGS := -pthread

.PHONY: all assets host clean test check-ps4-sdk

all: check-ps4-sdk assets $(ELF)

check-ps4-sdk:
ifndef PS4_PAYLOAD_SDK
	$(error PS4_PAYLOAD_SDK is undefined. Set PS4_PAYLOAD_SDK for PS4 builds, or run 'make host' for the local simulator)
endif

FRONTEND_SRCS := $(shell find frontend/src -type f 2>/dev/null) \
                 frontend/index.html frontend/package.json frontend/vite.config.js \
                 scripts/embed_assets.py

assets: backend/include/assets.h

backend/include/assets.h: $(FRONTEND_SRCS)
	cd frontend && npm run build
	python3 scripts/embed_assets.py frontend/dist backend/include/assets.h

$(ELF): check-ps4-sdk $(SRCS) backend/include/assets.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(ELF_LDFLAGS)

host: assets $(SRCS)
	$(HOST_CC) -DHOST_SIM $(CFLAGS) -o $(HOST_BIN) $(SRCS) $(HOST_LDFLAGS)

clean:
	rm -f $(ELF) $(HOST_BIN) backend/include/assets.h

test: check-ps4-sdk $(ELF)
	$(PS4_DEPLOY) -h $(PS4_HOST) -p $(PS4_PORT) $(ELF)
