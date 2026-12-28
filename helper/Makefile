TARGET     = orbis_save_helper.prx
BUILD_DIR  = build

ifeq ($(origin CC),default)
CC := clang
endif
ifeq ($(origin LD),default)
LD := ld.lld
endif

OO_PS4_TOOLCHAIN ?= /home/faahiero/.local/share/ps4-sdk/OpenOrbis
GOLDHEN_SDK      ?= /home/faahiero/.local/share/ps4-sdk/GoldHEN_Plugins_SDK
CREATE_FSELF     ?= $(OO_PS4_TOOLCHAIN)/bin/linux/create-fself
PRX_PAID         ?= 0x3800000000000011
PRX_CRT          ?= $(GOLDHEN_SDK)/build/crtprx.o

CFLAGS = -std=c11 -target x86_64-pc-freebsd12-elf -fPIC -O2 -funwind-tables \
         -Wall -Wextra -Werror -Wshadow -Wundef -Wstrict-prototypes \
         -D__ORBIS__ -D_POSIX_C_SOURCE=200809L -D_BSD_SOURCE -D__BSD_VISIBLE=1 \
         -isysroot $(OO_PS4_TOOLCHAIN) \
         -isystem $(OO_PS4_TOOLCHAIN)/include \
         -I$(GOLDHEN_SDK)/include

LDFLAGS = -m elf_x86_64 -pie -e _init --eh-frame-hdr \
          --script $(OO_PS4_TOOLCHAIN)/link.x \
          -L$(OO_PS4_TOOLCHAIN)/lib

LIBS = -lkernel -lc -lSceNet -lSceSaveData -lSceUserService

.PHONY: all clean

all: $(TARGET)

$(BUILD_DIR)/orbis_save_helper.o: orbis_save_helper.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/orbis_save_helper.elf: $(BUILD_DIR)/orbis_save_helper.o
	$(LD) $(LDFLAGS) $(PRX_CRT) $< $(LIBS) -o $@

$(TARGET): $(BUILD_DIR)/orbis_save_helper.elf
	OO_PS4_TOOLCHAIN=$(OO_PS4_TOOLCHAIN) $(CREATE_FSELF) --in=$< --out=$(BUILD_DIR)/orbis_save_helper.oelf --lib=$(TARGET) --paid=$(PRX_PAID)

clean:
	rm -rf $(BUILD_DIR) $(TARGET)
