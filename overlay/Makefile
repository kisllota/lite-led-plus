#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

APP_TITLE	:=	Lite-LED+
APP_AUTHOR	:=	tsarevrar
APP_VERSION	:=	2.0.0

TARGET		:=	lite-led-plus
BUILD		:=	build
PRODUCTS	:=	../products/overlay
SOURCES		:=	source
DATA		:=	data
INCLUDES	:=	include

NO_ICON		:=  1

ifneq ($(wildcard $(TOPDIR)/libs/libultrahand/ultrahand.mk),)
	include $(TOPDIR)/libs/libultrahand/ultrahand.mk
else
	INCLUDES += $(patsubst $(TOPDIR)/%,%,$(wildcard $(TOPDIR)/libs/libultrahand/include)) \
	            $(patsubst $(TOPDIR)/%,%,$(wildcard $(TOPDIR)/libs/libultrahand/libtesla/include)) \
	            $(patsubst $(TOPDIR)/%,%,$(wildcard $(TOPDIR)/libs/libultrahand/libultra/include)) \
	            $(patsubst $(TOPDIR)/%,%,$(wildcard $(TOPDIR)/libs/libultrahand/common/include))
	SOURCES  += $(patsubst $(TOPDIR)/%,%,$(wildcard $(TOPDIR)/libs/libultrahand/libultra/source))
endif

DEFINES	:=	-DAPP_VERSION=\"$(APP_VERSION)\" -DUSING_WIDGET_DIRECTIVE=1
ARCH	:=	-march=armv8-a+simd+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS	:=	-g -Wall -Os -ffunction-sections -fdata-sections $(ARCH) $(DEFINES)
CFLAGS	+=	$(INCLUDE) -D__SWITCH__
CXXFLAGS	:= $(CFLAGS) -fno-exceptions -fno-rtti -std=c++23 -Wno-unused-function -Wno-deprecated-declarations -Wno-dangling-else
ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map) -Wl,--gc-sections -Wl,--as-needed
LIBS	:= -lcurl -lz -lmbedtls -lmbedx509 -lmbedcrypto -lnx

LIBDIRS	:= $(PORTLIBS) $(LIBNX)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(PRODUCTS)/$(TARGET)
export TOPDIR	:=	$(CURDIR)
export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) $(foreach dir,$(DATA),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

ifeq ($(strip $(CPPFILES)),)
	export LD	:=	$(CC)
else
	export LD	:=	$(CXX)
endif

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES))
export OFILES_SRC	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES 	:=	$(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN	:=	$(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(NO_ICON)),)
	export NROFLAGS += --icon=$(APP_ICON)
endif

ifeq ($(strip $(NO_NACP)),)
	export NROFLAGS += --nacp=$(OUTPUT).nacp
endif

.PHONY: $(BUILD) clean all

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@[ -d $(PRODUCTS) ] || mkdir -p $(PRODUCTS)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@rm -fr $(BUILD) $(PRODUCTS)/$(TARGET).ovl $(PRODUCTS)/$(TARGET).nro $(PRODUCTS)/$(TARGET).nacp $(PRODUCTS)/$(TARGET).elf

else
.PHONY:	all

DEPENDS	:=	$(OFILES:.o=.d)

all	:	 $(OUTPUT).ovl

$(OUTPUT).ovl		:	$(OUTPUT).elf $(OUTPUT).nacp
	@elf2nro $< $@ $(NROFLAGS)
	@printf 'ULTR' >> $@
	@echo "built ... $(notdir $(OUTPUT).ovl) (with ULTR signature)"

$(OUTPUT).elf	:	$(OFILES)
$(OFILES_SRC)	: $(HFILES_BIN)

%.bin.o	%_bin.h :	%.bin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

endif
