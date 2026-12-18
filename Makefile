PS4_HOST ?= ps4
PS4_PORT ?= 9021

ifdef PS4_PAYLOAD_SDK
    include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk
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
	backend/src/http_server.c

CFLAGS       := -Wall -Werror -O2 -g -pthread -Ibackend/include
ELF_LDFLAGS  :=
HOST_LDFLAGS := -pthread

.PHONY: all assets host clean test check-ps4-sdk

all: check-ps4-sdk assets $(ELF)

check-ps4-sdk:
ifndef PS4_PAYLOAD_SDK
	$(error PS4_PAYLOAD_SDK is undefined. Set PS4_PAYLOAD_SDK for PS4 builds, or run 'make host' for the local simulator)
endif

assets:
	cd frontend && npm run build
	python3 scripts/embed_assets.py frontend/dist backend/include/assets.h

$(ELF): check-ps4-sdk $(SRCS) backend/include/assets.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(ELF_LDFLAGS)

host: assets $(SRCS)
	$(HOST_CC) -DHOST_SIM $(CFLAGS) -o $(HOST_BIN) $(SRCS) $(HOST_LDFLAGS)

clean:
	rm -f $(ELF) $(HOST_BIN) backend/include/assets.h

test: check-ps4-sdk $(ELF)
	$(PS4_DEPLOY) -h $(PS4_HOST) -p $(PS4_PORT) $^
