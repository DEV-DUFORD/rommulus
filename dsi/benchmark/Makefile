export BLOCKSDS ?= /opt/blocksds/core
WONDERFUL_TOOLCHAIN ?= /opt/wonderful
export PATH := $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-arm-none-eabi/bin:$(PATH)
FFMPEG ?= ffmpeg
BUILD := ../build/avc-bench
ROM := ../dist/RomMulusBench.nds
FS := $(BUILD)/nitrofs
REV := 3ca57b7a2e6d55413f4e187b867ac0c245079e0d
VENDOR := $(BUILD)/miraclient-3ds-$(REV)
DSI := $(VENDOR)/dsi/source
AVC := $(VENDOR)/third_party/pvavc
SDK := $(BLOCKSDS)/libs/libnds
ARM7 := $(BLOCKSDS)/sys/arm7/main_core/arm7_minimal.elf
DECODER := avc_bitstream avcdec_api deblock dpb fmo header itrans mb_access \
           pred_inter pred_intra reflist residual slice vlc
ASM := deblock_arm interp_arm interp2_arm itrans_arm mc_arm
AVC_OBJECTS := $(addprefix $(BUILD)/,$(addsuffix .o,video vdec_pvavc fastmem $(DECODER) $(ASM)))
OBJECTS := $(BUILD)/main.o $(BUILD)/replay.o $(AVC_OBJECTS)
COMMON := -std=gnu11 -O2 -fno-strict-aliasing -I$(DSI) -I$(AVC)/include -I$(AVC)/src
ARCH := -mcpu=arm946e-s+nofp -specs=$(BLOCKSDS)/sys/crts/dsi_arm9.specs
CFLAGS := $(ARCH) $(COMMON) -I$(SDK)/include -ffunction-sections -fdata-sections -MMD -MP

# Keep variable-pitch deblocking and the common Baseline hot paths in ARM9 ITCM.
HOT := EdgeLoop_Luma_generic EdgeLoop_Chroma_generic residual_block_place \
       BitstreamShowBits BitstreamReadBits BitstreamRead1Bit AVC_BitstreamFillCache \
       ChromaDiagonalMC_SIMD ChromaHorizontalMC_SIMD ChromaVerticalMC_SIMD \
       InterpretMBModeP DecodeCBP InterMBPrediction InitNeighborAvailability predict_nnz \
       se_v ue_v residual DecodeSlice DecodeMB ChromaMotionComp BitstreamByteAlign

.PHONY: all check decoder
.DELETE_ON_ERROR:
all: $(ROM)

decoder: $(BUILD)/libavc.a

$(BUILD)/libavc.a: $(AVC_OBJECTS)
	arm-none-eabi-ar rcs $@ $^
	mkdir -p $(BUILD)/include
	cp $(DSI)/vdec.h $(DSI)/fastmem.h $(DSI)/log.h $(BUILD)/include/
	cat $(VENDOR)/LICENSE $(AVC)/NOTICE $(AVC)/patent_disclaimer.txt > $(BUILD)/avc-notices.txt

$(BUILD)/video.o: ../source/stream/video.c $(VENDOR)/.ready
	arm-none-eabi-gcc $(CFLAGS) -marm -Wall -Wextra -c $< -o $@

$(BUILD)/miraclient.tar.gz:
	@mkdir -p $(BUILD)
	curl -fsSL --retry 2 https://codeload.github.com/i4M1k0SU/miraclient-3ds/tar.gz/$(REV) -o $@

$(VENDOR)/.ready: $(BUILD)/miraclient.tar.gz Makefile
	echo "aa6551101f11dd5ae6ff6e3313ff108807bf968e1ef31e358e2103c098b899ff  $<" | sha256sum -c -
	tar xzf $< -C $(BUILD) $(addprefix miraclient-3ds-$(REV)/,LICENSE third_party/pvavc \
	    dsi/tools/place-sections.sh $(addprefix dsi/source/,vdec.h vdec_pvavc.c fastmem.c fastmem.h log.h))
	touch $@

$(BUILD)/verify: replay.c replay.h $(VENDOR)/.ready
	$(CC) $(COMMON) -o $@ replay.c $(DSI)/vdec_pvavc.c $(DSI)/fastmem.c $(AVC)/src/*.c

$(BUILD)/verified: clips.py $(BUILD)/verify
	mkdir -p $(FS)
	python3 clips.py "$(FFMPEG)" $(BUILD)/verify $(FS)
	cat $(VENDOR)/LICENSE $(AVC)/NOTICE $(AVC)/patent_disclaimer.txt \
	    $(SDK)/licenses/LICENSE* $(dir $(ARM7))COPYING > $(FS)/notices.txt
	touch $@

check: $(BUILD)/verified

$(BUILD)/main.o $(BUILD)/replay.o: $(BUILD)/%.o: %.c replay.h $(VENDOR)/.ready
	arm-none-eabi-gcc $(CFLAGS) -marm -Wall -Wextra -c $< -o $@

$(BUILD)/fastmem.o $(BUILD)/vdec_pvavc.o: $(BUILD)/%.o: $(VENDOR)/.ready
	arm-none-eabi-gcc $(CFLAGS) -mthumb -c $(DSI)/$*.c -o $@

$(addprefix $(BUILD)/,$(addsuffix .o,$(DECODER))): $(BUILD)/%.o: $(VENDOR)/.ready
	@arm-none-eabi-gcc $(CFLAGS) -marm -DPVAVC_ASM -c $(AVC)/src/$*.c -o $@
	@sh $(VENDOR)/dsi/tools/place-sections.sh $@ itcm $(HOT) dtcm CLIP_TAB QP_CLIP_TAB \
	    ALPHA_TABLE BETA_TABLE

$(addprefix $(BUILD)/,$(addsuffix .o,$(ASM))): $(BUILD)/%.o: $(VENDOR)/.ready
	@arm-none-eabi-gcc $(ARCH) -marm -x assembler-with-cpp -c $(AVC)/src/$*.s -o $@
	@sh $(VENDOR)/dsi/tools/place-sections.sh $@ itcm $(HOT)

$(BUILD)/bench.elf: $(OBJECTS)
	arm-none-eabi-gcc $(ARCH) -mthumb -Wl,--defsym=__dtcm_data_size=9216 \
	    -Wl,-Map,$(BUILD)/bench.map -o $@ $^ -L$(SDK)/lib -Wl,--start-group -lnds9 -lm -lc -Wl,--end-group
	arm-none-eabi-size $@

$(ROM): $(BUILD)/bench.elf $(BUILD)/verified ../meta/icon.png $(ARM7)
	@mkdir -p $(dir $@)
	$(BLOCKSDS)/tools/ndstool/ndstool -c $@ -7 $(ARM7) -9 $< -uc 3 -g RMBH DF "ROMMULUSBEN" \
	    -b ../meta/icon.png "RomMulus Bench;DSi H.264 Benchmark;DEV-DUFORD" -d $(FS)

-include $(OBJECTS:.o=.d)
