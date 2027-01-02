# RomMulus for PlayStation Portable (PSPSDK + GU 3D + libcurl + mbedTLS + ARK-4 SystemControl)

PSPDEV      ?= $(HOME)/pspdev
PREFIX      := $(PSPDEV)/bin/psp-

CC          := $(PREFIX)gcc
CXX         := $(PREFIX)g++
LD          := $(PREFIX)gcc
FIXUP       := $(PREFIX)fixup-imports
PRXGEN      := $(PREFIX)prxgen
MKSFO       := $(PSPDEV)/bin/mksfoex
PACK_PBP    := $(PSPDEV)/bin/pack-pbp

APP_VERSION ?= 0.5.2

NAME        := RomMulus
BUILD       := build/psp
DIST_DIR    := dist
ELF         := $(BUILD)/$(NAME).elf
PRX         := $(BUILD)/$(NAME).prx
SFO         := $(BUILD)/PARAM.SFO
EBOOT       := $(DIST_DIR)/EBOOT.PBP
AVC_PRX     := $(DIST_DIR)/rommulus_avc.prx
RETURN_PRX  := $(DIST_DIR)/rommulus_return.prx
POPS_DATA   := $(DIST_DIR)/pops_data.psp
POPS_BUILD  := $(BUILD)/pops
POPS_LIBS   := $(POPS_BUILD)/librommpsp_ps1vmc.a $(POPS_BUILD)/libwebpdecoder.a

ICON0       := meta/ICON0.PNG
PIC1        := meta/PIC1.PNG

PSPSDK      := $(PSPDEV)/psp/sdk
PSP_INC     := $(PSPDEV)/psp/include
PSP_LIB     := $(PSPDEV)/psp/lib

LIBCHDR_DIR := ../third_party/cores/genesis_plus_gx/libretro/deps/libchdr
LIBCHDR_LZMA_DIR := ../third_party/cores/genesis_plus_gx/libretro/deps/lzma-19.00
LIBCHDR_LZMA:= $(LIBCHDR_LZMA_DIR)/include
LIBCHDR_ZSTD:= ../third_party/cores/genesis_plus_gx/libretro/deps/zstd/lib
LIBCHDR_LRC := ../third_party/cores/genesis_plus_gx/libretro/libretro-common/include

DEFINES     := -D__PSP__ -D_PSP_FW_VERSION=660 \
               -DROMMPSP_HAS_LIBCURL \
               -DROMMPSP_HAS_ZLIB \
               -DROMMPSP_HAS_LIBCHDR \
               -DZSTD_DISABLE_ASM \
               -D_7ZIP_ST \
               -DJSON_NOEXCEPTION \
               -DROMMPSP_APP_VERSION=\"$(APP_VERSION)\"

INCLUDES    := -Icore/include \
               -Icore/third_party/lzma \
               -I$(LIBCHDR_DIR)/include \
               -I$(LIBCHDR_ZSTD) \
               -I$(LIBCHDR_LRC) \
               -Isource \
               -I../third_party \
               -I../third_party/libretro \
               -I$(PSP_INC) \
               -I$(PSP_INC)/ark \
               -I$(PSPSDK)/include

CHDR_CFLAGS := -G0 -O2 -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function -Wno-unused-variable -Wno-format \
               -ffunction-sections -fdata-sections $(DEFINES) \
               -I$(LIBCHDR_DIR)/include -I$(LIBCHDR_LZMA) -I$(LIBCHDR_ZSTD) -I$(LIBCHDR_LRC) \
               -I$(PSP_INC) -I$(PSPSDK)/include

LIBDIRS     := -L$(PSP_LIB) -L$(PSPSDK)/lib

PORT_LIBS   := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lopus -ljpeg -lz -lstdc++ -lm
# Note: psp-gcc's built-in *lib spec already appends -lc, -lpsputility, -lpsprtc,
# -lpspnet_inet, -lpspnet_resolver, -lpspsdk, -lpspmodinfo, -lpspuser at the end!
SDK_LIBS    := -lpspgum -lpspgu -lpspaudio \
               -lpsppower -lpspwlan \
               -lpspnet_apctl -lpspnet \
               -lpspctrl -lpspdisplay -lpspge \
               -lpspsystemctrl_user -lpspdebug -lpspkubridge

CFLAGS      := -G0 -Os -Wall -Wno-unused-parameter -ffunction-sections -fdata-sections \
               $(DEFINES) $(INCLUDES)

CXXFLAGS    := -G0 -std=c++17 -Os -Wall -Wno-unused-parameter -Wno-psabi \
               -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti \
               $(DEFINES) $(INCLUDES)

LDFLAGS     := -G0 $(LIBDIRS) -specs=$(PSPSDK)/lib/prxspecs \
               -Wl,-q,-T$(PSPSDK)/lib/linkfile.prx \
               -Wl,-zmax-page-size=128

CORE_SRCS := \
    core/src/romm_theme.cpp \
    core/src/romm_url.cpp \
    core/src/crypto_utils.cpp \
    core/src/psp_formats.cpp \
    core/src/psx_popstation.cpp \
    core/src/pops_artwork.cpp \
    core/src/streaming_protocol.cpp \
    core/src/webrtc_protocol.cpp \
    core/src/emulator_registry.cpp \
    core/src/romm_json.cpp \
    core/src/romm_api.cpp \
    core/src/http_client_curl.cpp \
    core/src/storage.cpp \
    core/src/controls.cpp \
    core/src/rom_match.cpp \
    core/src/save_sync.cpp \
    core/src/lzma_paged_dec.cpp \
    core/src/archive_extract.cpp \
    core/src/qr_code.cpp

APP_SRCS := \
    source/main.cpp \
    source/platform/psp_launcher.cpp \
    source/platform/platform_psp.cpp \
    source/stream/ws_client_psp.cpp \
    source/stream/webrtc_session_psp.cpp \
    source/stream/stream_session_psp.cpp \
    source/ui/gu_graphics.cpp \
    source/ui/controls_menu.cpp \
    source/ui/texture_cache_psp.cpp \
    source/ui/gamepad_keyboard.cpp \
    source/ui/romm_app_psp.cpp \
    source/ui/romm_app_psp_render.cpp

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

CHDR_SRCS := \
    libchdr_bitstream.c \
    libchdr_cdrom.c \
    libchdr_chd.c \
    libchdr_flac.c \
    libchdr_huffman.c

ZSTD_COMMON_SRCS := \
    entropy_common.c \
    error_private.c \
    fse_decompress.c \
    zstd_common.c \
    xxhash.c

ZSTD_DEC_SRCS := \
    huf_decompress.c \
    zstd_ddict.c \
    zstd_decompress.c \
    zstd_decompress_block.c

CHDR_LZMA_SRCS := \
    LzFind.c \
    LzmaEnc.c

CHDR_OBJS := $(addprefix $(BUILD)/libchdr/,$(CHDR_SRCS:.c=.o)) \
             $(addprefix $(BUILD)/chdr_lzma/,$(CHDR_LZMA_SRCS:.c=.o)) \
             $(addprefix $(BUILD)/zstd_c/,$(ZSTD_COMMON_SRCS:.c=.o)) \
             $(addprefix $(BUILD)/zstd_d/,$(ZSTD_DEC_SRCS:.c=.o))

ASM_SRCS := \
    source/stream/sce_mpeg_imports.S

OBJS := $(addprefix $(BUILD)/,$(CORE_SRCS:.cpp=.o) $(APP_SRCS:.cpp=.o) $(LZMA_SRCS:.c=.o) $(ASM_SRCS:.S=.o)) $(CHDR_OBJS)
DEPS := $(OBJS:.o=.d)
VERSION_STAMP := $(BUILD)/.version_$(APP_VERSION)

.PHONY: all clean return-prx pops-data

all: $(EBOOT) $(AVC_PRX) $(RETURN_PRX) $(POPS_DATA)

$(BUILD)/avc_mode/exports.c: avc_mode/exports.exp
	@mkdir -p $(dir $@)
	$(PREFIX)build-exports -b $< > $@

$(BUILD)/avc_mode/exports.o: $(BUILD)/avc_mode/exports.c
	$(CC) $(CFLAGS) -c $< -o $@

# PSP-1000 / ARK-4 6.61: install beside EBOOT.PBP, not as a permanent plugin.
$(AVC_PRX): $(BUILD)/avc_mode/main.o $(BUILD)/avc_mode/imports.o $(BUILD)/avc_mode/exports.o
	@mkdir -p $(dir $@)
	$(LD) -G0 -nostdlib $(LIBDIRS) -Wl,-q,-T$(PSPSDK)/lib/linkfile.prx -Wl,-zmax-page-size=128 \
	    -o $(BUILD)/avc_mode/module.elf $^ -lpspmodinfo -lpspkernel
	$(FIXUP) $(BUILD)/avc_mode/module.elf
	$(PRXGEN) $(BUILD)/avc_mode/module.elf $@

return-prx: $(RETURN_PRX)
pops-data: $(POPS_DATA)

$(RETURN_PRX): return_prx/main.c return_prx/Makefile
	@mkdir -p $(DIST_DIR)
	$(MAKE) -C return_prx PSPDEV=$(PSPDEV)
	cp return_prx/build/rommulus_return.prx $@

$(POPS_DATA): pops_launcher/main.c pops_launcher/imports.S pops_launcher/Makefile
	@mkdir -p $(DIST_DIR)
	$(MAKE) -C pops_launcher PSPDEV=$(PSPDEV)

$(BUILD)/libchdr/%.o: $(LIBCHDR_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CHDR_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/chdr_lzma/%.o: $(LIBCHDR_LZMA_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CHDR_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/zstd_c/%.o: $(LIBCHDR_ZSTD)/common/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CHDR_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/zstd_d/%.o: $(LIBCHDR_ZSTD)/decompress/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CHDR_CFLAGS) -MMD -MP -c $< -o $@

$(VERSION_STAMP):
	@mkdir -p $(BUILD)
	@rm -f $(BUILD)/.version_*
	@touch $@

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) -G0 -I$(PSPSDK)/include -I$(PSP_INC) -c $< -o $@

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -O2 -Wno-sign-compare -MMD -MP -c $< -o $@

$(BUILD)/core/src/lzma_paged_dec.o: core/src/lzma_paged_dec.cpp $(VERSION_STAMP)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -O3 -MMD -MP -c $< -o $@

$(BUILD)/%.o: %.cpp $(VERSION_STAMP)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(POPS_BUILD)/.built: core/pops/CMakeLists.txt cores/psp-toolchain.cmake $(ICON0) $(PIC1)
	PSPDEV="$(PSPDEV)" cmake -G Ninja -S core/pops -B $(POPS_BUILD) -DCMAKE_BUILD_TYPE=MinSizeRel \
	    -DCMAKE_TOOLCHAIN_FILE="$(CURDIR)/cores/psp-toolchain.cmake"
	cmake --build $(POPS_BUILD) --target rommpsp_ps1vmc webpdecoder
	@touch $@

$(BUILD)/core/src/save_sync.o $(BUILD)/core/src/pops_artwork.o: CXXFLAGS += -I$(POPS_BUILD)/upstream/include -I$(POPS_BUILD)/webp -I$(POPS_BUILD)
$(BUILD)/core/src/save_sync.o $(BUILD)/core/src/pops_artwork.o: $(POPS_BUILD)/.built

$(ELF): $(OBJS)
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(OBJS) $(PSPSDK)/lib/prxexports.o -Wl,--start-group $(POPS_LIBS) $(PORT_LIBS) -Wl,--end-group $(SDK_LIBS)
	$(FIXUP) $@

$(PRX): $(ELF)
	$(PRXGEN) $< $@

$(SFO): $(VERSION_STAMP)
	@mkdir -p $(BUILD)
	$(MKSFO) -d MEMSIZE=1 "RomMulus" $@

$(EBOOT): $(PRX) $(SFO) $(ICON0) $(PIC1)
	@mkdir -p $(DIST_DIR)
	$(PACK_PBP) $@ $(SFO) $(ICON0) NULL NULL $(PIC1) NULL $(PRX) NULL
	@echo "==> Built PlayStation Portable EBOOT: $@"
	@ls -lh $@

clean:
	$(MAKE) -C return_prx clean
	$(MAKE) -C pops_launcher clean
	rm -rf $(BUILD) $(EBOOT) $(RETURN_PRX) $(AVC_PRX)

-include $(DEPS)
