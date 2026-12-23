#---------------------------------------------------------------------------------
# pkgi_bgdl: PKGi's VSH plugin (see ../include/pkgi_bgdl.h).  `make' builds
#   pkgi_bgdl.sprx   the signed, padded plugin that PKGi loads into the XMB
#   pkgi_bgdl.prx    the module before signing
# `make DEBUG=1' builds a version that logs every step (make clean first).
# Needs a PSL1GHT with PRX support (prxgen, lv2-prx.ld, libvsh, ppu/share/prx-stub)
# and ps3mapi-lib with vshlink installed in portlibs (its `make install').
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/ppu_rules

TARGET		:=	pkgi_bgdl
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	../include

CFLAGS		=	-O2 -Wall -mcpu=cell $(MACHDEP) $(INCLUDE) -I$(PORTLIBS)/include
# make DEBUG=1: a debug build that logs every step (see source/main.c)
ifneq ($(strip $(DEBUG)),)
CFLAGS		+=	-DPKGI_BGDL_DEBUG
endif
CXXFLAGS	=	$(CFLAGS)
ASFLAGS		=	$(MACHDEP) $(INCLUDE)

# -nostdlib: no newlib, no libgcc unless listed in LIBS, no start files.
LDFLAGS		=	$(MACHDEP) -nostdlib -Wl,-Map,$(notdir $@).map

# vshlink's server (ps3mapi-lib), lv2 calls, the XMB's exports (libvsh:
# stdc, vshtask, ...), then libgcc
LIBS		:=	-L$(PORTLIBS)/lib -lps3mapi_vshlink_plugin -llv2 -lvsh -lgcc

# HEN/Cobra load a VSH plugin only if the file is at least as long as its SCE
# header says (header + ELF size); a signed module is shorter, so pad it.
SPRX_FLAGS	:=	--pad

LIBDIRS		:=

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export PLUGINDIR	:=	$(CURDIR)
export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)
export BUILDDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.S)))

export LD	:=	$(CC)

export OFILES	:=	$(CFILES:.c=.o) $(SFILES:.S=.o)

export INCLUDE	:=	$(foreach dir,$(INCLUDES), -I$(CURDIR)/$(dir)) \
					$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
					$(LIBPSL1GHT_INC) \
					-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib) \
					$(LIBPSL1GHT_LIB)

.PHONY: $(BUILD) clean

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(OUTPUT).prx $(OUTPUT).prx.elf $(OUTPUT).sprx

else

DEPENDS	:=	$(OFILES:.o=.d)

all: $(OUTPUT).sprx

$(OUTPUT).prx: $(OFILES) esecron.o

# Import stubs for the XMB's esecron library (esecron/esecron.nids), built
# like PSL1GHT's libvsh: the stubs and the import record, linked into one object.
STUB_SRC	:=	$(PSL1GHT)/ppu/share/prx-stub

esecron.o: $(PLUGINDIR)/esecron/exports.h $(PLUGINDIR)/esecron/config.h
	@echo esecron stubs
	@$(CC) $(MACHDEP) -mregnames -mcpu=cell -D__ASSEMBLY__ -Wa,-mcell -iquote $(PLUGINDIR)/esecron \
		$(LIBPSL1GHT_INC) -c $(STUB_SRC)/exports.S -o esecron-exports.o
	@$(CC) -w -iquote $(PLUGINDIR)/esecron $(LIBPSL1GHT_INC) -S -m32 $(STUB_SRC)/libexport.c -o esecron-libexport.s
	@$(CC) -c esecron-libexport.s -o esecron-libexport.o
	@$(PREFIX)ld -r esecron-exports.o esecron-libexport.o -o $@

-include $(DEPENDS)

endif
