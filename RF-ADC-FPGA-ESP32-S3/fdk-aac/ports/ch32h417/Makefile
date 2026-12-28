# CH32H417 dual-core FDK-AAC xHE decoder build.
# Override CROSS_COMPILE for MounRiver/WCH GCC, for example:
#   make CROSS_COMPILE=/opt/MounRiver_Studio/toolchain/RISC-V\ Embedded\ GCC/bin/riscv-none-elf-

CROSS_COMPILE ?= riscv-none-elf-
CC      := $(CROSS_COMPILE)gcc
CXX     := $(CROSS_COMPILE)g++
AR      := $(CROSS_COMPILE)ar
OBJCOPY := $(CROSS_COMPILE)objcopy
SIZE    := $(CROSS_COMPILE)size

PORT_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
FDK_DIR  ?= $(abspath $(PORT_DIR)/../..)
EVT_DIR  ?= $(abspath $(PORT_DIR)/../../../EVT)
BUILD_DIR ?= $(PORT_DIR)/build

ARCH_FLAGS ?= -march=rv32imac_zicsr -mabi=ilp32
COMMON_FLAGS := $(ARCH_FLAGS) -Os -ffunction-sections -fdata-sections \
  -fno-common -Wall -Wextra -Wno-unused-parameter
CFLAGS   := $(COMMON_FLAGS) -std=gnu11
CXXFLAGS := $(COMMON_FLAGS) -std=gnu++11 -fno-exceptions -fno-rtti \
  -fno-use-cxa-atexit -fno-threadsafe-statics -DFDK_CUSTOM_ALLOCATOR=1 \
  -DFDK_CUSTOM_ALLOCATOR_OVERLAYS=1 -DFDK_AAC_MAX_CHANNELS=2 \
  -DFDK_AAC_MAX_FRAME_SAMPLES=2048 -DFDK_TRANSPORT_BUFFER_BYTES=4096 \
  -DFDK_PCM_LIMITER_MAX_CHANNELS=2 \
  -DFDK_PCM_LIMITER_MAX_SAMPLE_RATE=48000 \
  -DFDK_WORKBUFFER5_FRAME_MULTIPLIER=1 \
  -DFDK_EXTERNAL_WORKBUFFER5=1 -DFDK_COMPACT_WORKBUFFER5=1
LDFLAGS  := $(ARCH_FLAGS) -nostartfiles --specs=nano.specs --specs=nosys.specs \
  -Wl,--gc-sections

FDK_MODULES := libAACdec libArithCoding libDRCdec libMpegTPDec \
  libPCMutils libSACdec libSBRdec libFDK libSYS
FDK_SOURCES := $(foreach module,$(FDK_MODULES),\
  $(wildcard $(FDK_DIR)/$(module)/src/*.cpp))
FDK_OBJECTS := $(patsubst $(FDK_DIR)/%.cpp,$(BUILD_DIR)/fdk/%.o,$(FDK_SOURCES))

FDK_INCLUDES := \
  -I$(FDK_DIR)/libAACdec/include -I$(FDK_DIR)/libSYS/include \
  -I$(FDK_DIR)/libArithCoding/include -I$(FDK_DIR)/libDRCdec/include \
  -I$(FDK_DIR)/libMpegTPDec/include -I$(FDK_DIR)/libPCMutils/include \
  -I$(FDK_DIR)/libSACdec/include -I$(FDK_DIR)/libSBRdec/include \
  -I$(FDK_DIR)/libFDK/include
PORT_INCLUDES := -I$(PORT_DIR)/include
SDK_INCLUDES := -I$(EVT_DIR)/EXAM/SRC/Core \
  -I$(EVT_DIR)/EXAM/SRC/Peripheral/inc -I$(EVT_DIR)/EXAM/SRC/Debug \
  -I$(EVT_DIR)/EXAM/RCC/Get_CLK/V5F/User

V5_C_SOURCES := \
  $(EVT_DIR)/EXAM/SRC/Debug/debug.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_gpio.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_rcc.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_usart.c \
  $(EVT_DIR)/EXAM/RCC/Get_CLK/V5F/User/system_ch32h417.c
V5_CPP_SOURCES := $(PORT_DIR)/src/fdk_ch32_allocator.cpp \
  $(PORT_DIR)/src/fdk_ch32_decoder.cpp $(PORT_DIR)/src/main_v5.cpp
V5_C_OBJECTS := $(patsubst %.c,$(BUILD_DIR)/v5/%.o,$(notdir $(V5_C_SOURCES)))
V5_CPP_OBJECTS := $(patsubst $(PORT_DIR)/src/%.cpp,$(BUILD_DIR)/v5/%.o,$(V5_CPP_SOURCES))
V5_STARTUP := $(BUILD_DIR)/v5/startup_ch32h417_v5f.o

V3_C_SOURCES := $(EVT_DIR)/EXAM/RCC/Get_CLK/V3F/User/system_ch32h417.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_flash.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_gpio.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_rcc.c \
  $(PORT_DIR)/src/main_v3.c
V3_C_OBJECTS := $(patsubst %.c,$(BUILD_DIR)/v3/%.o,$(notdir $(V3_C_SOURCES)))
V3_STARTUP := $(BUILD_DIR)/v3/startup_ch32h417_v3f.o

.PHONY: all clean size host-probe
all: $(BUILD_DIR)/ch32h417-fdk-aac.bin size

$(BUILD_DIR)/libfdk-decoder.a: $(FDK_OBJECTS)
	@mkdir -p $(@D)
	$(AR) rcs $@ $^

$(BUILD_DIR)/fdk/%.o: $(FDK_DIR)/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(FDK_INCLUDES) -c $< -o $@

$(BUILD_DIR)/v5/%.o: $(PORT_DIR)/src/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(FDK_INCLUDES) $(PORT_INCLUDES) $(SDK_INCLUDES) \
	  -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/v5/%.o: $(EVT_DIR)/EXAM/SRC/Debug/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SDK_INCLUDES) -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/v5/%.o: $(EVT_DIR)/EXAM/SRC/Peripheral/src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SDK_INCLUDES) -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/v5/system_ch32h417.o: $(EVT_DIR)/EXAM/RCC/Get_CLK/V5F/User/system_ch32h417.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SDK_INCLUDES) -DCore_V5F=1 -c $< -o $@

$(V5_STARTUP): $(EVT_DIR)/EXAM/SRC/Startup/startup_ch32h417_v5f.S
	@mkdir -p $(@D)
	$(CC) $(COMMON_FLAGS) -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/ch32h417-v5f.elf: $(V5_STARTUP) $(V5_C_OBJECTS) \
    $(V5_CPP_OBJECTS) $(BUILD_DIR)/libfdk-decoder.a
	$(CXX) $(LDFLAGS) -T$(PORT_DIR)/ld/ch32h417_v5f.ld \
	  -Wl,--undefined=fdk_ch32_decoder_configure \
	  -Wl,--undefined=fdk_ch32_decoder_decode \
	  -Wl,--undefined=fdk_ch32_decoder_close \
	  -Wl,-Map,$(@:.elf=.map) $^ -lm -o $@

$(BUILD_DIR)/v3/main_v3.o: $(PORT_DIR)/src/main_v3.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(EVT_DIR)/EXAM/SRC/Core \
	  -I$(EVT_DIR)/EXAM/SRC/Peripheral/inc \
	  -I$(EVT_DIR)/EXAM/SRC/Debug \
	  -I$(EVT_DIR)/EXAM/RCC/Get_CLK/V3F/User -DCore_V3F=1 -c $< -o $@

$(BUILD_DIR)/v3/system_ch32h417.o: $(EVT_DIR)/EXAM/RCC/Get_CLK/V3F/User/system_ch32h417.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(EVT_DIR)/EXAM/SRC/Core \
	  -I$(EVT_DIR)/EXAM/SRC/Peripheral/inc \
	  -I$(EVT_DIR)/EXAM/SRC/Debug \
	  -I$(EVT_DIR)/EXAM/RCC/Get_CLK/V3F/User -DCore_V3F=1 -c $< -o $@

$(BUILD_DIR)/v3/%.o: $(EVT_DIR)/EXAM/SRC/Peripheral/src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(EVT_DIR)/EXAM/SRC/Core \
	  -I$(EVT_DIR)/EXAM/SRC/Peripheral/inc \
	  -I$(EVT_DIR)/EXAM/SRC/Debug \
	  -I$(EVT_DIR)/EXAM/RCC/Get_CLK/V3F/User -DCore_V3F=1 -c $< -o $@

$(V3_STARTUP): $(EVT_DIR)/EXAM/SRC/Startup/startup_ch32h417_v3f.S
	@mkdir -p $(@D)
	$(CC) $(COMMON_FLAGS) -DCore_V3F=1 -c $< -o $@

$(BUILD_DIR)/ch32h417-v3f.elf: $(V3_STARTUP) $(V3_C_OBJECTS)
	$(CC) $(LDFLAGS) -T$(PORT_DIR)/ld/ch32h417_v3f.ld \
	  -Wl,-Map,$(@:.elf=.map) $^ -o $@

$(BUILD_DIR)/ch32h417-v3f.padded.bin: $(BUILD_DIR)/ch32h417-v3f.elf
	$(OBJCOPY) -O binary --gap-fill 0xff --pad-to 0x10000 $< $@

$(BUILD_DIR)/ch32h417-v5f.bin: $(BUILD_DIR)/ch32h417-v5f.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/ch32h417-fdk-aac.bin: $(BUILD_DIR)/ch32h417-v3f.padded.bin \
    $(BUILD_DIR)/ch32h417-v5f.bin
	@mkdir -p $(@D)
	cat $^ > $@

size: $(BUILD_DIR)/ch32h417-v3f.elf $(BUILD_DIR)/ch32h417-v5f.elf
	$(SIZE) $^

host-probe:
	cmake -S $(FDK_DIR) -B $(BUILD_DIR)/host-fdk \
	  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
	  -DBUILD_PROGRAMS=OFF -DFDK_AAC_INSTALL_CMAKE_CONFIG_MODULE=OFF \
	  -DFDK_AAC_INSTALL_PKGCONFIG_MODULE=OFF \
	  -DCMAKE_CXX_FLAGS="-DFDK_CUSTOM_ALLOCATOR \
	    -DFDK_CUSTOM_ALLOCATOR_OVERLAYS -DFDK_AAC_MAX_CHANNELS=2 \
	    -DFDK_AAC_MAX_FRAME_SAMPLES=2048 \
	    -DFDK_TRANSPORT_BUFFER_BYTES=4096 \
	    -DFDK_PCM_LIMITER_MAX_CHANNELS=2 \
	    -DFDK_PCM_LIMITER_MAX_SAMPLE_RATE=48000 \
	    -DFDK_WORKBUFFER5_FRAME_MULTIPLIER=1 \
	    -DFDK_EXTERNAL_WORKBUFFER5=1 -DFDK_COMPACT_WORKBUFFER5=1"
	cmake --build $(BUILD_DIR)/host-fdk --parallel
	$(CXX_FOR_BUILD) -std=c++11 -O2 -DFDK_CUSTOM_ALLOCATOR \
	  -DFDK_CUSTOM_ALLOCATOR_OVERLAYS \
	  -DFDK_AAC_MAX_CHANNELS=2 \
	  -DFDK_AAC_MAX_FRAME_SAMPLES=2048 \
	  -DFDK_TRANSPORT_BUFFER_BYTES=4096 \
	  -DFDK_PCM_LIMITER_MAX_CHANNELS=2 \
	  -DFDK_PCM_LIMITER_MAX_SAMPLE_RATE=48000 \
	  -DFDK_WORKBUFFER5_FRAME_MULTIPLIER=1 \
	  -DFDK_EXTERNAL_WORKBUFFER5=1 -DFDK_COMPACT_WORKBUFFER5=1 \
	  -DFDK_PROBE_FAST_KIB=$(PROBE_FAST_KIB) \
	  -DFDK_PROBE_BULK_KIB=$(PROBE_BULK_KIB) \
	  $(FDK_INCLUDES) $(PORT_INCLUDES) $(PORT_DIR)/src/fdk_ch32_allocator.cpp \
	  $(PORT_DIR)/tests/host_memory_probe.cpp \
	  $(BUILD_DIR)/host-fdk/libfdk-aac.a -o $(BUILD_DIR)/host-memory-probe
	$(BUILD_DIR)/host-memory-probe $(XHE_RAW) $(XHE_SIZES)

CXX_FOR_BUILD ?= c++
PROBE_FAST_KIB ?= 9
PROBE_BULK_KIB ?= 190
XHE_RAW ?= $(PORT_DIR)/../../../mcu-pilot/assets/sintel_24kbps.raw
XHE_SIZES ?= $(PORT_DIR)/../../../mcu-pilot/assets/sintel_24kbps.sizes

clean:
	rm -rf $(BUILD_DIR)
