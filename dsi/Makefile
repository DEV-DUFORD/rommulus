# RomMulus for Nintendo DSi (BlocksDS ARM9 + ARM7 DSWifi + mbedTLS + libcurl + NitroFS)

export BLOCKSDS            ?= /opt/blocksds/core
export BLOCKSDSEXT         ?= /opt/blocksds/external
export WONDERFUL_TOOLCHAIN ?= /opt/wonderful
PREFIX              := $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-arm-none-eabi/bin/arm-none-eabi-

CC      := $(PREFIX)gcc
CXX     := $(PREFIX)g++
LD      := $(PREFIX)g++
BIN2C   := $(BLOCKSDS)/tools/bin2c/bin2c
NDSTOOL := $(BLOCKSDS)/tools/ndstool/ndstool

APP_VERSION ?= 0.5.2

NAME       := RomMulus
BUILD      := build/arm9
DIST_DIR   := dist
ELF        := $(BUILD)/$(NAME).elf
MAP        := $(BUILD)/$(NAME).map
ROM        := $(DIST_DIR)/$(NAME).nds

ARM7ELF    := $(BLOCKSDS)/sys/arm7/main_core/arm7_dswifi.elf
SPECS      := $(BLOCKSDS)/sys/crts/dsi_arm9.specs
ICON       := meta/icon.png
NITROFS    := nitrofs
STREAM_LIBS := build/stream-libs
AVC_BUILD := build/avc-bench
STREAM_CORE := ../3ds/core

BOOTLOADER_BUILD := bootloader/build
LOAD_BIN         := $(BOOTLOADER_BUILD)/load.bin
BOOTSTUB_BIN     := $(BOOTLOADER_BUILD)/bootstub.bin

ARCH    := -mthumb -mcpu=arm946e-s+nofp
DEFINES := -D__NDS__ -D__BLOCKSDS__ -DARM9 \
           -DROMMDSI_HAS_LIBCURL \
           -DROMMDSI_HAS_ZLIB \
           -D_7ZIP_ST \
           -DJSON_NOEXCEPTION \
           -DROMMDSI_APP_VERSION=\"$(APP_VERSION)\"

INCLUDES := -Icore/include \
            -I$(STREAM_CORE)/include \
            -I$(STREAM_LIBS)/opus-1.5.2/include \
            -Icore/third_party/lzma \
            -Isource \
            -I../third_party \
            -I$(BUILD)/bin \
            -I$(BLOCKSDS)/libs/libnds/include \
            -I$(BLOCKSDS)/libs/dswifi/include \
            -I$(BLOCKSDSEXT)/libcurl/include \
            -I$(BLOCKSDSEXT)/mbedtls/include

LIBDIRS := -L$(BLOCKSDS)/libs/libnds/lib \
           -L$(BLOCKSDS)/libs/dswifi/lib \
           -L$(BLOCKSDSEXT)/libcurl/lib \
           -L$(BLOCKSDSEXT)/mbedtls/lib

LIBS    := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -ldswifi9 -lnds9 -lz -lstdc++ -lm -lc

CFLAGS   := $(ARCH) -Os -Wall -Wno-unused-parameter -ffunction-sections -fdata-sections \
            $(DEFINES) $(INCLUDES) -specs=$(SPECS)

CXXFLAGS := $(ARCH) -std=c++17 -Os -Wall -Wno-unused-parameter -Wno-psabi \
            -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti \
            $(DEFINES) $(INCLUDES) -specs=$(SPECS)

LDFLAGS  := $(ARCH) $(LIBDIRS) -Wl,-Map,$(MAP) -Wl,--gc-sections -Wl,--defsym=__dtcm_data_size=9216 \
            -Wl,--start-group $(LIBS) -Wl,--end-group -specs=$(SPECS)

CORE_SRCS := \
    core/src/stream.cpp \
    core/src/stream_controls.cpp \
    core/src/romm_theme.cpp \
    core/src/romm_url.cpp \
    core/src/crypto_utils.cpp \
    core/src/emulator_registry.cpp \
    core/src/romm_json.cpp \
    core/src/romm_api.cpp \
    core/src/http_client_curl.cpp \
    core/src/storage.cpp \
    core/src/rom_match.cpp \
    core/src/save_sync.cpp \
    core/src/lzma_paged_dec.cpp \
    core/src/archive_extract.cpp \
    core/src/qr_code.cpp

APP_SRCS := \
    source/stream/session.cpp \
    source/stream/transport.cpp \
    source/main.cpp \
    source/platform/nds_chainloader.cpp \
    source/platform/platform_dsi.cpp \
    source/ui/fb_graphics.cpp \
    source/ui/touch_keyboard.cpp \
    source/ui/stream_controls_menu.cpp \
    source/ui/texture_cache_dsi.cpp \
    source/ui/romm_app_dsi.cpp \
    source/ui/romm_app_dsi_render.cpp

LZMA_SRCS := \
    core/third_party/lzma/7zAlloc.c \
    core/third_party/lzma/7zArcIn.c \
    core/third_party/lzma/7zBuf.c \
    core/third_party/lzma/7zCrc.c \
    core/third_party/lzma/7zCrcOpt.c \
    core/third_party/lzma/7zDec.c \
    core/third_party/lzma/7zStream.c \
    core/third_party/lzma/Bcj2.c \
    core/third_party/lzma/Bra.c \
    core/third_party/lzma/Bra86.c \
    core/third_party/lzma/CpuArch.c \
    core/third_party/lzma/Delta.c \
    core/third_party/lzma/Lzma2Dec.c \
    core/third_party/lzma/LzmaDec.c

BIN_OBJS := $(BUILD)/bin/load_bin.o $(BUILD)/bin/bootstub_bin.o
BIN_HDRS := $(BUILD)/bin/load_bin.h $(BUILD)/bin/bootstub_bin.h

PROTOCOL_OBJS := $(addprefix $(BUILD)/protocol/,streaming_protocol.o webrtc_protocol.o romm_url.o core_manifest.o crypto_utils.o)
OBJS := $(addprefix $(BUILD)/,$(CORE_SRCS:.cpp=.o) $(APP_SRCS:.cpp=.o) $(LZMA_SRCS:.c=.o)) $(BIN_OBJS) $(PROTOCOL_OBJS)
DEPS := $(OBJS:.o=.d)

BOOTLOADER_SRCS := $(wildcard bootloader/source/*.c bootloader/source/*.s bootloader/source/*.h bootloader/bootstub/*.s bootloader/arm9code/*.s bootloader/load.ld bootloader/Makefile)
VERSION_STAMP   := $(BUILD)/.version_$(APP_VERSION)

.PHONY: all clean bootloader

all: $(ROM)

$(STREAM_LIBS)/.ready: scripts/build-stream-libs.sh
	bash $<
	touch $@

$(AVC_BUILD)/libavc.a: benchmark/Makefile source/stream/video.c source/stream/video.h
	$(MAKE) -C benchmark decoder

$(BUILD)/protocol/webrtc_protocol.o: PROTOCOL_OPT = -marm -O3
$(BUILD)/protocol/%.o: $(STREAM_CORE)/src/%.cpp Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -include cstdint -fexceptions -O2 $(PROTOCOL_OPT) -MMD -MP -c $< -o $@

# Keep Opus transform and range-decoding loops in ARM9 instruction RAM.
OPUS_HOT := opus_fft_impl clt_mdct_backward_c comb_filter ec_dec_update \
            ec_dec_icdf ec_dec_bit_logp ec_decode ec_dec_bits ec_tell_frac
$(STREAM_LIBS)/libopus-dsi.a: $(STREAM_LIBS)/.ready Makefile
	$(PREFIX)objcopy $(foreach fn,$(OPUS_HOT),--rename-section .text.$(fn)=.itcm.text.$(fn)) \
	    $(STREAM_LIBS)/opus-1.5.2/.libs/libopus.a $@

$(BUILD)/source/stream/session.o: source/stream/session.cpp $(AVC_BUILD)/libavc.a $(STREAM_LIBS)/.ready
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(AVC_BUILD)/include -MMD -MP -c $< -o $@

$(BUILD)/source/stream/transport.o: source/stream/transport.cpp $(STREAM_LIBS)/.ready
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -DMBEDTLS_SSL_DTLS_SRTP -MMD -MP -c $< -o $@
	$(PREFIX)objcopy --redefine-syms=$(STREAM_LIBS)/dtls.syms $@

bootloader: $(LOAD_BIN) $(BOOTSTUB_BIN)

$(VERSION_STAMP):
	@mkdir -p $(BUILD)
	@rm -f $(BUILD)/.version_*
	@touch $@

# Serialized bootloader & bin2c rules (safe under parallel make -j)
$(LOAD_BIN): $(BOOTLOADER_SRCS)
	$(MAKE) -C bootloader

$(BOOTSTUB_BIN): $(LOAD_BIN)
	@:

$(BUILD)/bin/load_bin.c: $(LOAD_BIN)
	@mkdir -p $(BUILD)/bin
	$(BIN2C) $< $(BUILD)/bin

$(BUILD)/bin/load_bin.h: $(BUILD)/bin/load_bin.c
	@:

$(BUILD)/bin/bootstub_bin.c: $(BOOTSTUB_BIN)
	@mkdir -p $(BUILD)/bin
	$(BIN2C) $< $(BUILD)/bin

$(BUILD)/bin/bootstub_bin.h: $(BUILD)/bin/bootstub_bin.c
	@:

$(BUILD)/bin/%.o: $(BUILD)/bin/%.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/source/platform/nds_chainloader.o: $(BIN_HDRS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -O2 -Wno-sign-compare -MMD -MP -c $< -o $@

$(BUILD)/core/src/lzma_paged_dec.o: core/src/lzma_paged_dec.cpp $(VERSION_STAMP)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -O3 -MMD -MP -c $< -o $@

$(BUILD)/%.o: %.cpp $(VERSION_STAMP)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(ELF): $(OBJS) $(STREAM_LIBS)/libopus-dsi.a $(AVC_BUILD)/libavc.a
	@mkdir -p $(dir $@)
	$(LD) -o $@ $(OBJS) $(AVC_BUILD)/libavc.a $(STREAM_LIBS)/libdtls.a \
	    $(STREAM_LIBS)/libopus-dsi.a $(LDFLAGS)

$(ROM): $(ELF) $(ICON) $(NITROFS)/cacert.pem
	@mkdir -p $(DIST_DIR)
	@mkdir -p $(BUILD)/licenses
	cat $(AVC_BUILD)/avc-notices.txt $(STREAM_LIBS)/notices.txt > $(BUILD)/licenses/stream-notices.txt
	$(NDSTOOL) -c $@ \
		-7 $(ARM7ELF) \
		-9 $(ELF) \
		-uc 3 \
		-g RMLS DF "ROMMULUS" \
		-b $(ICON) "RomMulus;RomM Client & Save Sync;DEV-DUFORD" \
		-d $(NITROFS) $(BUILD)/licenses
	@echo "==> Built Nintendo DSi ROM: $@"
	@ls -lh $@

clean:
	$(MAKE) -C bootloader clean
	rm -rf $(BUILD) $(ROM)

-include $(DEPS)
