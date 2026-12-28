# Native P1 USB-C USBFS CDC transport bring-up for streaming the IQ fixture.
# V3F launcher uses the SDK's V5-only STOP path. This image
# intentionally does not use WCH-LinkE's virtual serial port.

CROSS_COMPILE ?= riscv64-unknown-elf-
CC := $(CROSS_COMPILE)gcc
CXX := $(CROSS_COMPILE)g++
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump
SIZE := $(CROSS_COMPILE)size
PORT_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
ROOT_DIR := $(abspath $(PORT_DIR)/../..)
SDK_DIR := $(ROOT_DIR)/EVT/EXAM/SRC
CDC_DIR := $(ROOT_DIR)/EVT/EXAM/USBFS/DEVICE/SimulateCDC
BUILD_DIR := $(PORT_DIR)/build
include $(ROOT_DIR)/mcu-pilot/ch32h417/libc.mk
ARCH := -march=rv32imafc_zicsr_zifencei -mabi=ilp32f
CFLAGS := $(ARCH) $(LIBC_SPECS) -Os -std=gnu11 -ffunction-sections -fdata-sections \
  -msmall-data-limit=0 -Wall -Wextra -Wno-unused-parameter \
  -DCore_V5F -I$(CDC_DIR)/Common -I$(CDC_DIR)/V5F/User \
  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug
LDFLAGS := $(ARCH) -nostartfiles $(LIBC_SPECS) \
  -Wl,--gc-sections -Wl,--no-relax
OBJECTS := $(BUILD_DIR)/startup.o $(BUILD_DIR)/main.o \
  $(BUILD_DIR)/uart_shim.o $(BUILD_DIR)/usb_device.o $(BUILD_DIR)/usb_isr.o \
  $(BUILD_DIR)/usb_desc.o \
  $(BUILD_DIR)/system.o $(BUILD_DIR)/rcc.o $(BUILD_DIR)/debug.o
V3_OBJECTS := $(BUILD_DIR)/v3/startup.o $(BUILD_DIR)/v3/main.o \
  $(BUILD_DIR)/v3/system.o $(BUILD_DIR)/v3/rcc.o $(BUILD_DIR)/v3/pwr.o \
  $(BUILD_DIR)/v3/gpio.o $(BUILD_DIR)/v3/flash_boot.o
# The freestanding V3F image only needs Picolibc's header search path.
V3_ARCH := -march=rv32imac_zicsr_zifencei -mabi=ilp32 $(filter --specs=%picolibc.specs,$(LIBC_SPECS))
V3_DDC_OBJECTS := $(BUILD_DIR)/v3ddc/startup.o $(BUILD_DIR)/v3ddc/main.o \
  $(BUILD_DIR)/v3ddc/ddc_frontend.o $(BUILD_DIR)/v3ddc/system.o \
  $(BUILD_DIR)/v3ddc/rcc.o $(BUILD_DIR)/v3ddc/pwr.o $(BUILD_DIR)/v3ddc/gpio.o \
  $(BUILD_DIR)/v3ddc/adc.o $(BUILD_DIR)/v3ddc/dma.o $(BUILD_DIR)/v3ddc/tim.o \
  $(BUILD_DIR)/v3ddc/flash_boot.o
V3_DDC_INCLUDES := -I$(ROOT_DIR)/mcu-pilot/ch32h417/include

.PHONY: all clean size v3-ddc-elf
all: $(BUILD_DIR)/ch32h417-native-usb-loopback.bin size

$(BUILD_DIR)/v3/startup.o: $(SDK_DIR)/Startup/startup_ch32h417_v3f.S
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -c $< -o $@

$(BUILD_DIR)/v3/main.o: $(PORT_DIR)/src/v3_main.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -Os -std=gnu11 \
	  -ffunction-sections -fdata-sections -msmall-data-limit=0 -DCore_V3F \
	  -I$(CDC_DIR)/V3F/User -I$(SDK_DIR)/Core \
	  -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug -c $< -o $@

$(BUILD_DIR)/v3/system.o: $(CDC_DIR)/V3F/User/system_ch32h417.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -Os -std=gnu11 \
	  -ffunction-sections -fdata-sections -msmall-data-limit=0 -DCore_V3F \
	  -I$(CDC_DIR)/V3F/User -I$(SDK_DIR)/Core \
	  -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug -c $< -o $@

$(BUILD_DIR)/v3/rcc.o: $(SDK_DIR)/Peripheral/src/ch32h417_rcc.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -Os -std=gnu11 \
	  -ffunction-sections -fdata-sections -msmall-data-limit=0 -DCore_V3F \
	  -I$(CDC_DIR)/V3F/User -I$(SDK_DIR)/Core \
	  -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug -c $< -o $@

$(BUILD_DIR)/v3/pwr.o: $(SDK_DIR)/Peripheral/src/ch32h417_pwr.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -Os -std=gnu11 \
	  -ffunction-sections -fdata-sections -msmall-data-limit=0 -DCore_V3F \
	  -I$(CDC_DIR)/V3F/User -I$(SDK_DIR)/Core \
	  -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug -c $< -o $@

$(BUILD_DIR)/v3/gpio.o: $(SDK_DIR)/Peripheral/src/ch32h417_gpio.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -Os -std=gnu11 \
	  -ffunction-sections -fdata-sections -msmall-data-limit=0 -DCore_V3F \
	  -I$(CDC_DIR)/V3F/User -I$(SDK_DIR)/Core \
	  -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug -c $< -o $@

$(BUILD_DIR)/v3/flash_boot.o: $(ROOT_DIR)/mcu-pilot/ch32h417-blink/src/flash_boot.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -Os -std=gnu11 \
	  -ffunction-sections -fdata-sections -msmall-data-limit=0 -DCore_V3F \
	  -I$(CDC_DIR)/V3F/User -I$(SDK_DIR)/Core \
	  -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug -c $< -o $@

$(BUILD_DIR)/v3.elf: $(V3_OBJECTS) $(SDK_DIR)/Ld/V3F/Link_v3f.ld
	$(CC) $(V3_ARCH) -nostdlib \
	  -Wl,--gc-sections -Wl,--no-relax \
	  -T$(SDK_DIR)/Ld/V3F/Link_v3f.ld \
	  -Wl,-Map,$(BUILD_DIR)/v3.map $(V3_OBJECTS) -lgcc -o $@

# V3F DDC front end: ADC/TIM3/DMA + NCO/resampler, reporting 48 ksps pairs
# to the V5F through the fixed SHARED ring. See
# mcu-pilot/ch32h417/design-v3f-ddc.md. The DDC source is shared with the
# V5F image and compiled for RV32IMAC. Hot table copies fit in the reserved
# V3F CPU data region and avoid the measured flash-data access bottleneck.
V3_DDC_PREFILTER_8X ?= 1
V3_DDC_CIC_GAIN_SHIFT ?= $(if $(filter 1,$(V3_DDC_PREFILTER_8X)),1,0)
V3_DDC_POST_GAIN_SHIFT ?= 1
V3_DDC_ADC_BUFFERED ?= 0
V3_DDC_ADC_SAMPLE_TIME ?= 5
V3_DDC_ADC_DISABLE_HW_CAL ?= 0
V3_DDC_ADC_CAL_VOLTAGE ?= 1
# Optional analysis flags, e.g. -g for source-level RV32 instruction profiles.
V3_DDC_EXTRA_CFLAGS ?=
V3_DDC_SAMPLE_RATE ?= 2000000
V3_DDC_BANK_SAMPLES ?= 800
V3_DDC_INPUT_STRIDE ?= 8
V3_DDC_CIC_DECIMATION ?= 1
V3_DDC_TUNE_HZ ?= 778000
V3_DDC_TRIM_RESAMPLER ?= 0
V3_DDC_DEFS := -DDREAM_CH32_RF_ADC_SAMPLE_RATE=$(V3_DDC_SAMPLE_RATE)u \
  -DDREAM_CH32_RF_TUNE_HZ=$(V3_DDC_TUNE_HZ)u \
  -DDREAM_CH32_ADC_BUFFERED=$(V3_DDC_ADC_BUFFERED) \
  -DDREAM_CH32_ADC_SAMPLE_TIME=$(V3_DDC_ADC_SAMPLE_TIME) \
  -DDREAM_CH32_ADC_DISABLE_HW_CAL=$(V3_DDC_ADC_DISABLE_HW_CAL) \
  -DDREAM_CH32_ADC_CAL_VOLTAGE=$(V3_DDC_ADC_CAL_VOLTAGE) \
  -DDREAM_CH32_RF_CIC_DECIMATION=$(V3_DDC_CIC_DECIMATION)u \
  -DDREAM_CH32_RF_INPUT_STRIDE=$(V3_DDC_INPUT_STRIDE)u \
  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=$(V3_DDC_BANK_SAMPLES)u \
  -DDREAM_CH32_RF_CIC_GAIN_SHIFT=$(V3_DDC_CIC_GAIN_SHIFT)u \
  -DDREAM_CH32_RF_POST_GAIN_SHIFT=$(V3_DDC_POST_GAIN_SHIFT)u \
  $(if $(filter 1,$(V3_DDC_PREFILTER_8X)),-DDREAM_CH32_RF_PREFILTER_8X=1,) \
  $(if $(filter 1,$(V3_DDC_TRIM_RESAMPLER)),-DDREAM_CH32_RF_TRIM_RESAMPLER=1,) \
  $(if $(filter 1250000 2500000,$(V3_DDC_SAMPLE_RATE)),-DDREAM_CH32_RF_FIR_HALFWORD_LOADS=1 -DDREAM_CH32_RF_FIR_UNROLL2=1,) \
  -DDREAM_CH32_RF_FAST_TABLES=1 -DDREAM_CH32_RF_V3_FAST_TABLES=1
.PHONY: v3-ddc-mode-FORCE
$(BUILD_DIR)/v3ddc/.rf_mode: v3-ddc-mode-FORCE
	@mkdir -p $(@D)
	@printf '%s' '$(V3_DDC_DEFS) $(V3_DDC_EXTRA_CFLAGS)' > $@.tmp; \
	  cmp -s $@.tmp $@ || mv $@.tmp $@; rm -f $@.tmp
$(BUILD_DIR)/v3ddc/%.o: $(SDK_DIR)/Startup/startup_ch32h417_v3f.S
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -c $< -o $@
$(BUILD_DIR)/v3ddc/main.o: $(PORT_DIR)/src/v3_ddc_main.c $(PORT_DIR)/Makefile $(ROOT_DIR)/mcu-pilot/ch32h417/include/dream_ch32_v3_ddc_link.h $(BUILD_DIR)/v3ddc/.rf_mode
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 $(V3_DDC_EXTRA_CFLAGS) -ffreestanding -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -Wall -Wextra -Wno-unused-parameter -DCore_V3F $(V3_DDC_DEFS) \
	  $(V3_DDC_INCLUDES) -I$(CDC_DIR)/V3F/User -I$(SDK_DIR)/Core \
	  -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug -c $< -o $@
$(BUILD_DIR)/v3ddc/ddc_frontend.o: $(ROOT_DIR)/mcu-pilot/ch32h417/src/dream_ch32_rf_ddc.cpp $(PORT_DIR)/Makefile $(BUILD_DIR)/v3ddc/.rf_mode
	@mkdir -p $(@D)
	$(CXX) $(V3_ARCH) -O3 $(V3_DDC_EXTRA_CFLAGS) -std=gnu++11 -fno-exceptions -fno-rtti \
	  -fno-use-cxa-atexit -fno-threadsafe-statics -ffunction-sections \
	  -fdata-sections -msmall-data-limit=0 -Wall -Wextra \
	  -Wno-unused-parameter -DCore_V3F $(V3_DDC_DEFS) $(V3_DDC_INCLUDES) \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -c $< -o $@
$(BUILD_DIR)/v3ddc/system.o: $(CDC_DIR)/V3F/User/system_ch32h417.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -DCore_V3F -I$(CDC_DIR)/V3F/User \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug \
	  -c $< -o $@
$(BUILD_DIR)/v3ddc/rcc.o: $(SDK_DIR)/Peripheral/src/ch32h417_rcc.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -DCore_V3F -I$(CDC_DIR)/V3F/User \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug \
	  -c $< -o $@
$(BUILD_DIR)/v3ddc/pwr.o: $(SDK_DIR)/Peripheral/src/ch32h417_pwr.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -DCore_V3F -I$(CDC_DIR)/V3F/User \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug \
	  -c $< -o $@
$(BUILD_DIR)/v3ddc/gpio.o: $(SDK_DIR)/Peripheral/src/ch32h417_gpio.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -DCore_V3F -I$(CDC_DIR)/V3F/User \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug \
	  -c $< -o $@
$(BUILD_DIR)/v3ddc/adc.o: $(SDK_DIR)/Peripheral/src/ch32h417_adc.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -DCore_V3F -I$(CDC_DIR)/V3F/User \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug \
	  -c $< -o $@
$(BUILD_DIR)/v3ddc/dma.o: $(SDK_DIR)/Peripheral/src/ch32h417_dma.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -DCore_V3F -I$(CDC_DIR)/V3F/User \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug \
	  -c $< -o $@
$(BUILD_DIR)/v3ddc/tim.o: $(SDK_DIR)/Peripheral/src/ch32h417_tim.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -DCore_V3F -I$(CDC_DIR)/V3F/User \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug \
	  -c $< -o $@
$(BUILD_DIR)/v3ddc/flash_boot.o: $(ROOT_DIR)/mcu-pilot/ch32h417-blink/src/flash_boot.c
	@mkdir -p $(@D)
	$(CC) $(V3_ARCH) -O3 -std=gnu11 -ffunction-sections -fdata-sections \
	  -msmall-data-limit=0 -DCore_V3F -I$(CDC_DIR)/V3F/User \
	  -I$(SDK_DIR)/Core -I$(SDK_DIR)/Peripheral/inc -I$(SDK_DIR)/Debug \
	  -c $< -o $@

v3-ddc-elf: $(BUILD_DIR)/v3-ddc.elf
	$(SIZE) $(BUILD_DIR)/v3-ddc.elf
	@if $(OBJDUMP) -d --disassemble=memset $< | grep -Eq '# [[:xdigit:]]+ <memset>'; then \
	  echo "error: freestanding memset became a recursive builtin"; exit 1; fi

$(BUILD_DIR)/v3-ddc.elf: $(V3_DDC_OBJECTS) $(PORT_DIR)/ld/Link_v3f_ddc.ld
	$(CC) $(V3_ARCH) -nostdlib -Wl,--gc-sections -Wl,--no-relax \
	  -T$(PORT_DIR)/ld/Link_v3f_ddc.ld \
	  -Wl,-Map,$(BUILD_DIR)/v3-ddc.map $(V3_DDC_OBJECTS) -lgcc -o $@

$(BUILD_DIR)/startup.o: $(SDK_DIR)/Startup/startup_ch32h417_v5f.S
	@mkdir -p $(@D)
	$(CC) $(ARCH) -c $< -o $@

$(BUILD_DIR)/main.o: $(PORT_DIR)/src/main.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/uart_shim.o: $(PORT_DIR)/src/uart_shim.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/usb_device.o: $(CDC_DIR)/Common/ch32h417_usbfs_device.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -DUSBFS_IRQHandler=USBFS_IRQHandler_impl -c $< -o $@

$(BUILD_DIR)/usb_isr.o: $(PORT_DIR)/src/usb_isr.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/usb_desc.o: $(CDC_DIR)/Common/usb_desc.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/system.o: $(CDC_DIR)/V5F/User/system_ch32h417.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/rcc.o: $(SDK_DIR)/Peripheral/src/ch32h417_rcc.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/debug.o: $(SDK_DIR)/Debug/debug.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/v5.elf: $(OBJECTS) $(SDK_DIR)/Ld/V5F/Link_v5f.ld
	$(CC) $(LDFLAGS) -T$(SDK_DIR)/Ld/V5F/Link_v5f.ld \
	  -Wl,-Map,$(BUILD_DIR)/v5.map $(OBJECTS) -o $@

$(BUILD_DIR)/v5.bin: $(BUILD_DIR)/v5.elf
	$(OBJCOPY) -O binary -j .init -j .loadcode -j .highcode -j .text $< $@

$(BUILD_DIR)/ch32h417-native-usb-loopback.bin: $(BUILD_DIR)/v3.elf $(BUILD_DIR)/v5.bin
	$(OBJCOPY) -O binary --gap-fill 0xff --pad-to 0x10000 \
	  -j .init -j .loadcode -j .highcode -j .text $< $@
	dd if=$(BUILD_DIR)/v5.bin of=$@ bs=1 seek=65536 conv=notrunc status=none

size: $(BUILD_DIR)/v5.elf
	$(SIZE) $<

clean:
	$(RM) -r $(BUILD_DIR)
