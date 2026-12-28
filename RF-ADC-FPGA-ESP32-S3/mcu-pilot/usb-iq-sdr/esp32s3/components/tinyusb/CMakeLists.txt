# Minimal ESP-IDF wrapper around the pinned upstream TinyUSB tree.  Build only
# the classes and controller needed by the Dream CDC + UAC2 device.
idf_component_register(
    SRCS
        "src/tusb.c"
        "src/common/tusb_fifo.c"
        "src/device/usbd.c"
        "src/class/cdc/cdc_device.c"
        "src/class/audio/audio_device.c"
        "src/portable/synopsys/dwc2/dwc2_common.c"
        "src/portable/synopsys/dwc2/dcd_dwc2.c"
    INCLUDE_DIRS "src"
    PRIV_INCLUDE_DIRS "src/device"
    REQUIRES freertos
    PRIV_REQUIRES esp_hw_support esp_hal_usb hal soc)

target_compile_options(${COMPONENT_LIB} PUBLIC
                       "-DCFG_TUSB_MCU=OPT_MCU_ESP32S3")

