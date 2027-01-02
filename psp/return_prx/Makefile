PSPDEV      ?= $(HOME)/pspdev
PSPSDK      := $(PSPDEV)/psp/sdk
PREFIX      := $(PSPDEV)/bin/psp-

CC          := $(PREFIX)gcc
FIXUP       := $(PREFIX)fixup-imports
PRXGEN      := $(PREFIX)prxgen

TARGET      := rommulus_return
BUILD       := build
ELF         := $(BUILD)/$(TARGET).elf
PRX         := $(BUILD)/$(TARGET).prx

CFLAGS      := -G0 -Os -Wall -Wno-unused-parameter -D_PSP_FW_VERSION=660 \
               -I$(PSPDEV)/psp/include -I$(PSPSDK)/include

LDFLAGS     := -G0 -nostartfiles -L$(PSPDEV)/psp/lib -L$(PSPSDK)/lib \
               -Wl,-q,-T$(PSPSDK)/lib/linkfile.prx \
               -Wl,-zmax-page-size=128

LIBS        := -nostdlib -lpspsystemctrl_kernel -lpspmodinfo -lpspsdk -lpspkernel

.PHONY: all clean

all: $(PRX)

$(BUILD)/main.o: main.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(ELF): $(BUILD)/main.o
	$(CC) $(LDFLAGS) -o $@ $< $(PSPSDK)/lib/prxexports.o $(LIBS)
	$(FIXUP) $@

$(PRX): $(ELF)
	$(PRXGEN) $< $@
	@ls -lh $@

clean:
	rm -rf $(BUILD)
