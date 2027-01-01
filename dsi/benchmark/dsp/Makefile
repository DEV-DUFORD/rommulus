export BLOCKSDS ?= /opt/blocksds/core
WONDERFUL_TOOLCHAIN ?= /opt/wonderful
export PATH := $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-arm-none-eabi/bin:$(PATH)
TEAK := $(BLOCKSDS)/libs/libteak
SDK := $(BLOCKSDS)/libs/libnds
ARM7 := $(BLOCKSDS)/sys/arm7/main_core/arm7_minimal.elf
BUILD := ../../build/dsp-bench
FS := $(BUILD)/nitrofs
AVC := ../../build/avc-bench
LIBS := ../../build/stream-libs
OPUS := $(LIBS)/opus-1.5.2
ROM := ../../dist/RomMulusDSP.nds
LLVM_TEAK_PATH ?= $(if $(wildcard ../../build/teak-tools/toolchain/llvm-teak/bin/clang),../../build/teak-tools,$(WONDERFUL_TOOLCHAIN))/toolchain/llvm-teak/bin
TC := $(LLVM_TEAK_PATH)/clang --target=teak -march=teak -integrated-as
ARM := -mcpu=arm946e-s+nofp -marm -specs=$(BLOCKSDS)/sys/crts/dsi_arm9.specs
CFLAGS := $(ARM) -O2 -std=gnu11 -Wall -Wextra -fno-strict-aliasing -ffunction-sections \
          -fdata-sections -I$(SDK)/include -I$(AVC)/include -I$(OPUS)/include -I$(OPUS)/celt \
          -I$(OPUS) -DHAVE_CONFIG_H -MMD -MP

.DELETE_ON_ERROR:
.PHONY: all
all: $(ROM)

$(BUILD) $(FS):
	mkdir -p $@

$(LIBS)/libopus-dsi.a: ../../scripts/build-stream-libs.sh ../../Makefile
	$(MAKE) -C ../.. build/stream-libs/libopus-dsi.a

$(AVC)/libavc.a: ../Makefile ../../source/stream/video.c ../../source/stream/video.h
	$(MAKE) -C .. decoder

$(AVC)/verified: ../clips.py ../replay.c ../replay.h $(AVC)/libavc.a
	$(MAKE) -C .. check

$(FS)/192x144.bin: $(AVC)/verified | $(FS)
	cp $(AVC)/nitrofs/192x144.bin $@

$(FS)/audio.bin: audio.py | $(FS)
	python3 $< $@

$(BUILD)/fft.inc: fft.py $(LIBS)/libopus-dsi.a | $(BUILD)
	python3 $< $(OPUS)/celt > $@

$(BUILD)/teak.o: teak.c protocol.h $(BUILD)/fft.inc
	$(TC) -O2 -ffreestanding -nostdlib -fno-builtin -fwrapv -fno-strict-aliasing -I$(TEAK)/include -I$(BUILD) \
	    -DTEAK -c $< -o $@ 2>$(BUILD)/teak.log || { tail -40 $(BUILD)/teak.log; exit 1; }

$(BUILD)/multiply.o: multiply.s | $(BUILD)
	$(TC) -x assembler-with-cpp -c $< -o $@

$(FS)/teak.tlf: $(BUILD)/teak.o $(BUILD)/multiply.o | $(FS)
	$(LLVM_TEAK_PATH)/ld.lld -o $(BUILD)/teak.elf $^ -T $(TEAK)/teak.ld -L$(TEAK)/lib \
	    -Map $(BUILD)/teak.map -nostdlib --start-group -lteak --end-group
	$(BLOCKSDS)/tools/teaktool/teaktool -i $(BUILD)/teak.elf -o $@

$(BUILD)/main.o: main.c $(AVC)/libavc.a $(LIBS)/libopus-dsi.a | $(BUILD)
	arm-none-eabi-gcc $(CFLAGS) -c $< -o $@

$(BUILD)/replay.o: ../replay.c $(AVC)/libavc.a | $(BUILD)
	arm-none-eabi-gcc $(ARM) -O2 -I$(AVC)/include -I$(SDK)/include -MMD -MP -c $< -o $@

$(BUILD)/bench.elf: $(BUILD)/main.o $(BUILD)/replay.o $(AVC)/libavc.a $(LIBS)/libopus-dsi.a
	arm-none-eabi-gcc $(ARM) -Wl,--defsym=__dtcm_data_size=9216 -Wl,--wrap=opus_fft_impl \
	    -Wl,-Map,$(BUILD)/bench.map -o $@ $^ -L$(SDK)/lib -Wl,--start-group -lnds9 -lm -lc -Wl,--end-group
	arm-none-eabi-size $@

$(ROM): $(BUILD)/bench.elf $(FS)/teak.tlf $(FS)/audio.bin $(FS)/192x144.bin ../../meta/icon.png $(ARM7) Makefile
	mkdir -p $(dir $@)
	cat $(AVC)/avc-notices.txt $(OPUS)/COPYING $(TEAK)/licenses/* $(SDK)/licenses/LICENSE* \
	    $(dir $(ARM7))COPYING > $(FS)/notices.txt
	sed -n '1,/\*\//p' $(OPUS)/celt/kiss_fft.c >> $(FS)/notices.txt
	sed -n '1,/\*\//p' $(OPUS)/celt/_kiss_fft_guts.h >> $(FS)/notices.txt
	$(BLOCKSDS)/tools/ndstool/ndstool -c $@ -7 $(ARM7) -9 $< -uc 3 -g RMDP DF "ROMMULUSDSP" \
	    -b ../../meta/icon.png "RomMulus DSP;DSi Opus Benchmark;DEV-DUFORD" -d $(FS)

-include $(BUILD)/main.d $(BUILD)/replay.d
