XC_DSC ?= xc-dsc-gcc
BIN2HEX ?= $(if $(findstring /,$(XC_DSC)),$(dir $(XC_DSC)))xc-dsc-bin2hex
DFP ?=
PACK_FLAG = $(if $(DFP),-mdfp="$(DFP)")
MCU ?= 33AK512MPS506
TARGET_FLAGS = -mcpu=$(MCU) $(PACK_FLAG)
TARGET_DIR = $(if $(filter 33AK512MPS506,$(MCU)),build,build/$(MCU))
HOST_CC ?= cc
PYTHON ?= python3
DOCKER ?= docker

.PHONY: all check docker clean
all: $(TARGET_DIR)/donglesdr.hex

$(TARGET_DIR)/donglesdr.elf: firmware.c ddc.c ddc.h | $(TARGET_DIR)
	$(XC_DSC) $(TARGET_FLAGS) -std=c11 -O2 -Wall -Wextra -Wl,-T,p$(MCU).gld,-Map=$(TARGET_DIR)/donglesdr.map -o $@ firmware.c ddc.c

$(TARGET_DIR)/donglesdr.hex: $(TARGET_DIR)/donglesdr.elf
	$(BIN2HEX) $(PACK_FLAG) $<

build/test_ddc: test_ddc.c ddc.c ddc.h | build
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -o $@ test_ddc.c ddc.c -lm

check: build/test_ddc
	./build/test_ddc
	$(PYTHON) capture.py --self-test

docker:
	$(DOCKER) buildx build --platform linux/amd64 --target artifacts --output type=local,dest=build/docker .

$(sort build $(TARGET_DIR)):
	mkdir -p $@

clean:
	$(RM) -r build
