cmake_minimum_required(VERSION 3.16)

option(DREAM_LIVE_SPI_IQ "Read IQ from the MS9280/2K CPLD SPI link" OFF)
# ESP-IDF discovers component dependencies in a separate CMake process.
set(ENV{DREAM_LIVE_SPI_IQ} "${DREAM_LIVE_SPI_IQ}")

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../components")
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(dream_live_pcm5102_s3)
