cmake_minimum_required(VERSION 3.20)
project(dream_baby_sdr_source LANGUAGES CXX)

set(SDRPP_SOURCE_DIR "$ENV{HOME}/repos/SDRPlusPlus" CACHE PATH
    "SDR++ source checkout")
set(SDRPP_BUILD_DIR "${SDRPP_SOURCE_DIR}/build" CACHE PATH
    "Matching SDR++ build directory")

if(NOT EXISTS "${SDRPP_SOURCE_DIR}/core/src/module.h")
    message(FATAL_ERROR "SDR++ headers not found under ${SDRPP_SOURCE_DIR}")
endif()
if(NOT EXISTS "${SDRPP_BUILD_DIR}/core/libsdrpp_core.dylib" AND
   NOT EXISTS "${SDRPP_BUILD_DIR}/core/libsdrpp_core.so")
    message(FATAL_ERROR "Build SDR++ first; sdrpp_core was not found in ${SDRPP_BUILD_DIR}/core")
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(RTAUDIO REQUIRED IMPORTED_TARGET rtaudio)
pkg_check_modules(VOLK REQUIRED IMPORTED_TARGET volk)
pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
find_package(Threads REQUIRED)

add_library(dream_baby_sdr_source SHARED
    src/main.cpp
    src/dream_cdc_control.cpp)
target_include_directories(dream_baby_sdr_source PRIVATE
    "${SDRPP_SOURCE_DIR}/core/src"
    "${SDRPP_SOURCE_DIR}/core/src/imgui"
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_directories(dream_baby_sdr_source PRIVATE
    "${SDRPP_BUILD_DIR}/core")
target_link_libraries(dream_baby_sdr_source PRIVATE
    sdrpp_core PkgConfig::RTAUDIO PkgConfig::VOLK PkgConfig::FFTW3F
    Threads::Threads)
target_compile_features(dream_baby_sdr_source PRIVATE cxx_std_17)
target_compile_options(dream_baby_sdr_source PRIVATE -O3 -Wall -Wextra)
set_target_properties(dream_baby_sdr_source PROPERTIES PREFIX "")
if(APPLE)
    target_link_options(dream_baby_sdr_source PRIVATE -undefined dynamic_lookup)
    set_target_properties(dream_baby_sdr_source PROPERTIES
        BUILD_RPATH "${SDRPP_BUILD_DIR}/core;/usr/local/lib")
elseif(UNIX)
    # Keep an out-of-tree development build loadable by the matching SDR++
    # executable.  CMake removes this build-tree RUNPATH when installing.
    set_target_properties(dream_baby_sdr_source PROPERTIES
        BUILD_RPATH "${SDRPP_BUILD_DIR}/core")
endif()

# Match SDR++'s own sdrpp_module.cmake install layout.  Use an explicit
# `lib` rather than GNUInstallDirs: SDR++ compiles this exact relative path
# into its Linux default modulesDirectory.
install(TARGETS dream_baby_sdr_source
    LIBRARY DESTINATION lib/sdrpp/plugins)

enable_testing()
add_executable(test_dream_cdc_control
    tests/test_cdc_control.cpp
    src/dream_cdc_control.cpp)
target_include_directories(test_dream_cdc_control PRIVATE src)
target_compile_features(test_dream_cdc_control PRIVATE cxx_std_17)
target_compile_options(test_dream_cdc_control PRIVATE -O2 -Wall -Wextra -Werror)
target_link_libraries(test_dream_cdc_control PRIVATE Threads::Threads)
add_test(NAME dream_cdc_control COMMAND test_dream_cdc_control)
