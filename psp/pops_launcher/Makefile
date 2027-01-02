PSPDEV ?= $(HOME)/pspdev
PSPSDK := $(PSPDEV)/psp/sdk
CC     := $(PSPDEV)/bin/psp-gcc
FIXUP  := $(PSPDEV)/bin/psp-fixup-imports
PRXGEN := $(PSPDEV)/bin/psp-prxgen

OUT_DIR := build
DIST    := ../dist/pops_data.psp

CFLAGS  := -Os -G0 -Wall -fno-builtin -D_PSP_FW_VERSION=600 -I$(PSPSDK)/include -I$(PSPDEV)/psp/include
ASFLAGS := -G0 -I$(PSPSDK)/include -I$(PSPDEV)/psp/include
LDFLAGS := -G0 -nostartfiles -L$(PSPSDK)/lib -L$(PSPDEV)/psp/lib \
           -Wl,-q,-T$(PSPSDK)/lib/linkfile.prx \
           -Wl,-zmax-page-size=128
LIBS    := -nostdlib -lpspuser -lpspsdk -lpspmodinfo

.PHONY: all clean

all: $(DIST)

$(OUT_DIR):
	@mkdir -p $(OUT_DIR) ../dist

$(OUT_DIR)/main.o: main.c | $(OUT_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUT_DIR)/imports.o: imports.S | $(OUT_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(OUT_DIR)/pops_launcher.elf: $(OUT_DIR)/main.o $(OUT_DIR)/imports.o
	$(CC) $(LDFLAGS) -o $@ $(OUT_DIR)/main.o $(OUT_DIR)/imports.o $(LIBS)
	$(FIXUP) $@

$(DIST): $(OUT_DIR)/pops_launcher.elf
	$(PRXGEN) $< $@
	@ls -lh $@

clean:
	rm -rf $(OUT_DIR) $(DIST)
