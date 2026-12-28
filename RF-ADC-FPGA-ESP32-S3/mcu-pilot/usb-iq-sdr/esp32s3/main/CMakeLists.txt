idf_component_register(SRCS "app_main.c" "usb_composite.c" "tune_protocol.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_driver_gpio esp_driver_i2s esp_driver_pcnt
                                esp_driver_uart heap
                                tinyusb
                       PRIV_REQUIRES esp_hw_support)

# Supply the project-owned CDC+UAC2 configuration and descriptor callbacks to
# the frozen TinyUSB master component.
idf_component_get_property(tusb_lib tinyusb COMPONENT_LIB)
target_include_directories(${tusb_lib} PUBLIC
                           "${CMAKE_CURRENT_SOURCE_DIR}")
target_sources(${tusb_lib} PRIVATE
               "${CMAKE_CURRENT_SOURCE_DIR}/usb_descriptors.c")
