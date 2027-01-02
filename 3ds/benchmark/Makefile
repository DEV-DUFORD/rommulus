DEVKITPRO ?= $(shell if [ -d /opt/devkitpro/devkitARM ]; then echo /opt/devkitpro; else echo $(HOME)/toolchains/devkitpro; fi)
DEVKITARM := $(DEVKITPRO)/devkitARM
export PATH := $(DEVKITARM)/bin:$(DEVKITPRO)/tools/bin:$(PATH)

FFMPEG ?= ffmpeg
BANNERTOOL ?= $(shell command -v bannertool || echo $(HOME)/bin/3ds-tools/bannertool)
MAKEROM ?= $(shell command -v makerom || echo $(HOME)/bin/3ds-tools/makerom)

BUILD := ../build/bench-3ds
DIST := ../dist
ROMFS := $(BUILD)/romfs
ELF := $(BUILD)/RomMulusBench.elf
THREEDSX := $(DIST)/RomMulusBench.3dsx
CIA := $(DIST)/RomMulusBench.cia
SMDH := $(BUILD)/RomMulusBench.smdh

REV := 3ca57b7a2e6d55413f4e187b867ac0c245079e0d
TARBALL := $(BUILD)/miraclient.tar.gz
DSI_TARBALL := ../../dsi/build/avc-bench/miraclient.tar.gz
VENDOR := $(BUILD)/miraclient-3ds-$(REV)
DSI_SRC := $(VENDOR)/dsi/source
AVC := $(VENDOR)/third_party/pvavc

CTRULIB := $(DEVKITPRO)/libctru
PORTLIBS := $(DEVKITPRO)/portlibs/3ds

DECODER := avc_bitstream avcdec_api deblock dpb fmo header itrans mb_access \
           pred_inter pred_intra reflist residual slice vlc
ASM := deblock_arm interp_arm interp2_arm itrans_arm mc_arm

AVC_C_OBJS := $(addprefix $(BUILD)/,$(addsuffix .o,$(DECODER)))
AVC_ASM_OBJS := $(addprefix $(BUILD)/,$(addsuffix .o,$(ASM)))
AVC_OBJECTS := $(BUILD)/vdec_pvavc_3ds.o $(AVC_C_OBJS) $(AVC_ASM_OBJS)
CORE_OBJECTS := $(BUILD)/crypto_utils.o $(BUILD)/webrtc_protocol.o
APP_OBJECTS := $(BUILD)/main.o $(BUILD)/replay.o $(CORE_OBJECTS)

ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
INCLUDES := -I. -I$(DSI_SRC) -I$(AVC)/include -I$(AVC)/src \
            -I../core/include -I$(CTRULIB)/include -I$(PORTLIBS)/include
COMMON_CFLAGS := -O3 -fno-strict-aliasing -ffunction-sections -fdata-sections -D__3DS__ $(ARCH) $(INCLUDES) -MMD -MP
CFLAGS := -std=gnu11 $(COMMON_CFLAGS)
CXXFLAGS := -std=gnu++17 $(COMMON_CFLAGS) -fno-rtti -Wall -Wextra -Wno-unused-parameter
LDFLAGS := -specs=3dsx.specs $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/bench.map
LIBS := -L$(CTRULIB)/lib -L$(PORTLIBS)/lib $(BUILD)/libavc.a -lcitro2d -lcitro3d -lopus -lmbedcrypto -lctru -lm

ITCM_SECTIONS := EdgeLoop_Luma_fixed EdgeLoop_Chroma_fixed VertInterp2MC HorzInterp2MC \
                 CreateAlign HorzInterp1MC VertInterp1MC DiagonalInterpMC itrans FullPelMC

.PHONY: all clean check cia 3dsx decoder
.DELETE_ON_ERROR:

all: $(THREEDSX) $(CIA)

3dsx: $(THREEDSX)
cia: $(CIA)
decoder: $(BUILD)/libavc.a
check: $(BUILD)/verified $(ROMFS)/audio.bin

$(TARBALL):
	@mkdir -p $(BUILD)
	@if [ -f "$(DSI_TARBALL)" ]; then \
		cp "$(DSI_TARBALL)" $@; \
	else \
		curl -fsSL --retry 2 https://codeload.github.com/i4M1k0SU/miraclient-3ds/tar.gz/$(REV) -o $@; \
	fi

$(VENDOR)/.ready: $(TARBALL) Makefile
	echo "aa6551101f11dd5ae6ff6e3313ff108807bf968e1ef31e358e2103c098b899ff  $<" | sha256sum -c -
	tar xzf $< -C $(BUILD) $(addprefix miraclient-3ds-$(REV)/,LICENSE third_party/pvavc \
	    dsi/source/vdec.h dsi/source/log.h)
	touch $@

$(BUILD)/verify: replay.c replay.h vdec_pvavc_3ds.c $(VENDOR)/.ready
	$(CC) -std=gnu11 -O2 -fno-strict-aliasing -I. -I$(DSI_SRC) -I$(AVC)/include -I$(AVC)/src \
	    -o $@ replay.c vdec_pvavc_3ds.c $(AVC)/src/*.c

$(BUILD)/verified: clips.py $(BUILD)/verify
	@mkdir -p $(ROMFS)
	python3 clips.py "$(FFMPEG)" $(BUILD)/verify $(ROMFS)
	cat $(VENDOR)/LICENSE $(AVC)/NOTICE $(AVC)/patent_disclaimer.txt > $(ROMFS)/notices.txt
	touch $@

$(ROMFS)/audio.bin: audio.py
	@mkdir -p $(ROMFS)
	python3 audio.py $@

$(BUILD)/vdec_pvavc_3ds.o: vdec_pvavc_3ds.c $(VENDOR)/.ready
	arm-none-eabi-gcc $(CFLAGS) -Wall -Wextra -c $< -o $@

$(AVC_C_OBJS): $(BUILD)/%.o: $(VENDOR)/.ready
	arm-none-eabi-gcc $(CFLAGS) -marm -DPVAVC_ASM -c $(AVC)/src/$*.c -o $@

$(AVC_ASM_OBJS): $(BUILD)/%.o: $(VENDOR)/.ready
	arm-none-eabi-gcc $(ARCH) -marm -x assembler-with-cpp -c $(AVC)/src/$*.s -o $@
	@for s in $(ITCM_SECTIONS); do \
		arm-none-eabi-objcopy --rename-section .itcm.text.$$s=.text.$$s $@ $@ 2>/dev/null || true; \
	done

$(BUILD)/libavc.a: $(AVC_OBJECTS)
	arm-none-eabi-ar rcs $@ $^
	@mkdir -p $(BUILD)/include
	cp $(DSI_SRC)/vdec.h $(DSI_SRC)/log.h $(BUILD)/include/

$(BUILD)/replay.o: replay.c replay.h $(VENDOR)/.ready
	arm-none-eabi-gcc $(CFLAGS) -Wall -Wextra -c $< -o $@

$(BUILD)/crypto_utils.o: ../core/src/crypto_utils.cpp
	@mkdir -p $(BUILD)
	arm-none-eabi-g++ $(CXXFLAGS) -c $< -o $@

$(BUILD)/webrtc_protocol.o: ../core/src/webrtc_protocol.cpp
	@mkdir -p $(BUILD)
	arm-none-eabi-g++ $(CXXFLAGS) -c $< -o $@

$(BUILD)/main.o: main.cpp replay.h $(VENDOR)/.ready
	arm-none-eabi-g++ $(CXXFLAGS) -c $< -o $@

$(ELF): $(APP_OBJECTS) $(BUILD)/libavc.a
	arm-none-eabi-g++ $(LDFLAGS) -o $@ $(APP_OBJECTS) $(LIBS)
	arm-none-eabi-size $@

$(SMDH): ../meta/icon.png
	@mkdir -p $(BUILD)
	smdhtool --create "RomMulus Bench" "Old 3DS/2DS H.264 Streaming Benchmark" "DEV-DUFORD" ../meta/icon.png $@

$(THREEDSX): $(ELF) $(SMDH) $(BUILD)/verified $(ROMFS)/audio.bin
	@mkdir -p $(DIST)
	3dsxtool $(ELF) $@ --smdh=$(SMDH) --romfs=$(ROMFS)

$(BUILD)/banner.bin: ../meta/banner.png ../meta/audio.wav
	@mkdir -p $(BUILD)
	"$(BANNERTOOL)" makebanner -i ../meta/banner.png -a ../meta/audio.wav -o $@

$(BUILD)/icon.icn: ../meta/icon.png
	@mkdir -p $(BUILD)
	"$(BANNERTOOL)" makesmdh -s "RomMulus Bench" -l "Old 3DS/2DS H.264 Streaming Benchmark" -p "DEV-DUFORD" -i ../meta/icon.png -o $@

$(CIA): $(ELF) bench.rsf $(BUILD)/banner.bin $(BUILD)/icon.icn $(BUILD)/verified $(ROMFS)/audio.bin
	@mkdir -p $(DIST)
	"$(MAKEROM)" -f cia -o $@ -elf $(ELF) -rsf bench.rsf \
	    -icon $(BUILD)/icon.icn -banner $(BUILD)/banner.bin \
	    -major 0 -minor 1 -micro 0 -exefslogo \
	    -DROMFS_DIR=$(ROMFS) -DAPP_ENCRYPTED=false

clean:
	rm -rf $(BUILD) $(THREEDSX) $(CIA)

-include $(wildcard $(BUILD)/*.d)
