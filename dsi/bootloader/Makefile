# BlocksDS standalone Makefile for DSi/DS ARM7+ARM9 NDS chainloader (load.bin + bootstub.bin)
BLOCKSDS            ?= /opt/blocksds/core
WONDERFUL_TOOLCHAIN ?= /opt/wonderful
PREFIX              := $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-arm-none-eabi/bin/arm-none-eabi-

CC      := $(PREFIX)gcc
OBJCOPY := $(PREFIX)objcopy

BUILD   ?= build
OUT_DIR ?= $(BUILD)

CFLAGS  := -std=gnu11 -Os -Wall -Wno-unused-parameter -Wno-sign-compare \
           -mcpu=arm7tdmi -mthumb -mthumb-interwork -DARM7 \
           -ffreestanding -fno-builtin -fno-strict-aliasing \
           -MMD -MP -I$(BLOCKSDS)/libs/libnds/include -Isource -I$(BUILD)

ASFLAGS := -mcpu=arm7tdmi -mthumb -mthumb-interwork -x assembler-with-cpp \
           -MMD -MP -I$(BLOCKSDS)/libs/libnds/include -Isource -I$(BUILD)

C_OBJS := $(addprefix $(BUILD)/, \
    boot.o dldi_patcher.o fat.o i2c.o lzss.o sdmmc.o tonccpy.o support.o)
ARM_C_OBJS := $(BUILD)/arm9clear.arm.o
S_OBJS := $(addprefix $(BUILD)/, \
    load_crt0.o bios.o io_dldi.o arm9mpu_reset.o)

OBJS := $(C_OBJS) $(ARM_C_OBJS) $(S_OBJS)

.PHONY: all clean

all: $(OUT_DIR)/load.bin $(OUT_DIR)/bootstub.bin

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: source/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/arm9clear.arm.o: source/arm9clear.arm.c | $(BUILD)
	$(CC) -std=gnu11 -Os -Wall -mcpu=arm946e-s -marm -DARM9 \
		-ffreestanding -fno-builtin -fno-strict-aliasing \
		-MMD -MP -I$(BLOCKSDS)/libs/libnds/include -Isource -c $< -o $@

$(BUILD)/%.o: source/%.s | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD)/mpu_reset.elf: arm9code/mpu_reset.s | $(BUILD)
	$(CC) -x assembler-with-cpp -I$(BLOCKSDS)/libs/libnds/include \
		-mcpu=arm946e-s -marm -nostdlib -Wl,-Ttext=0 -Wl,-e,_start $< -o $@

$(BUILD)/mpu_reset.bin: $(BUILD)/mpu_reset.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/arm9mpu_reset.o: $(BUILD)/mpu_reset.bin

$(BUILD)/load.elf: $(OBJS) load.ld
	$(CC) -mcpu=arm7tdmi -mthumb -mthumb-interwork -nostdlib -Tload.ld \
		-Wl,-Map,$(BUILD)/load.map -Wl,--no-warn-rwx-segments $(OBJS) -lgcc -o $@

$(OUT_DIR)/load.bin: $(BUILD)/load.elf
	mkdir -p $(dir $@)
	$(OBJCOPY) -O binary $< $@

$(BUILD)/bootstub.elf: bootstub/bootstub.s | $(BUILD)
	$(CC) -x assembler-with-cpp -marm -nostdlib -Wl,-Ttext=0 -Wl,-e,_start $< -o $@

$(OUT_DIR)/bootstub.bin: $(BUILD)/bootstub.elf
	mkdir -p $(dir $@)
	$(OBJCOPY) -O binary $< $@

clean:
	rm -rf $(BUILD)

-include $(OBJS:.o=.d)
