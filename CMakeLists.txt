cmake_minimum_required(VERSION 3.16)
project(AirBandScan C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "" FORCE)
endif()

find_package(Threads REQUIRED)
find_package(PkgConfig)

# ---------------------------------------------------------------------------
# RTL-SDR (required)
# ---------------------------------------------------------------------------
if(PkgConfig_FOUND)
    pkg_check_modules(RTLSDR QUIET librtlsdr)
endif()
if(NOT RTLSDR_FOUND)
    find_library(RTLSDR_LIBRARIES NAMES rtlsdr librtlsdr REQUIRED)
    find_path(RTLSDR_INCLUDE_DIRS NAMES rtl-sdr.h REQUIRED)
endif()

# ---------------------------------------------------------------------------
# Optional SDR back-ends (same detection as AirScope)
# ---------------------------------------------------------------------------
find_library(AIRSPY_LIBRARIES NAMES airspy libairspy)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(SDRPLAY_ARCH x64)
else()
    set(SDRPLAY_ARCH x86)
endif()
find_path(SDRPLAY_INCLUDE_DIRS NAMES sdrplay_api.h
    HINTS ${SDRPLAY_API_ROOT} "$ENV{SDRPLAY_API_PATH}" "$ENV{ProgramFiles}/SDRplay/API"
    PATH_SUFFIXES inc)
find_library(SDRPLAY_LIBRARIES NAMES sdrplay_api
    HINTS ${SDRPLAY_API_ROOT} "$ENV{SDRPLAY_API_PATH}" "$ENV{ProgramFiles}/SDRplay/API"
    PATH_SUFFIXES ${SDRPLAY_ARCH})
find_path(AIRSPYHF_INCLUDE_DIRS NAMES libairspyhf/airspyhf.h)
find_library(AIRSPYHF_LIBRARIES NAMES airspyhf libairspyhf)
# libiio: 1.x installs <iio/iio.h>, 0.x installs <iio.h> (both APIs are supported).
find_path(IIO_INCLUDE_DIRS NAMES iio/iio.h iio.h)
find_library(IIO_LIBRARIES NAMES iio libiio)
find_path(HACKRF_INCLUDE_DIRS NAMES libhackrf/hackrf.h)
find_library(HACKRF_LIBRARIES NAMES hackrf libhackrf)

option(WITH_AIRSPY  "Airspy support"  ON)
option(WITH_SDRPLAY "SDRplay support" ON)
option(WITH_HACKRF  "HackRF support"  ON)
option(WITH_AIRSPYHF "Airspy HF+ support" ON)
option(WITH_PLUTO  "PlutoSDR (libiio) support" ON)

# ---------------------------------------------------------------------------
# Web UI embedded into the binary (rebuilt when ui.html changes)
# ---------------------------------------------------------------------------
set(UI_SRC ${CMAKE_SOURCE_DIR}/src/web/ui.html)
set(UI_CPP ${CMAKE_BINARY_DIR}/ui_html.cpp)
add_custom_command(
    OUTPUT ${UI_CPP}
    COMMAND ${CMAKE_COMMAND} -DIN=${UI_SRC} -DOUT=${UI_CPP} -DNAME=kUiHtml
            -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${UI_SRC} ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "Embedding web UI")

add_executable(airbandscan
    src/main.cpp
    src/engine/config.cpp
    src/engine/scanner.cpp
    src/engine/channel.cpp
    src/engine/classifier.cpp
    src/engine/vad.cpp
    src/engine/digital.cpp
    src/engine/quarantine.cpp src/engine/gain_guard.cpp src/engine/iq_tap.cpp src/engine/dataset_store.cpp
    src/engine/recording_store.cpp
    src/engine/freq_registry.cpp
    src/notify/telegram.cpp
    src/notify/icecast.cpp
    src/notify/hub.cpp
    src/export/zip_writer.cpp
    src/export/exporter.cpp
    src/adsb/adsb.cpp
    src/audio/audio_files.cpp
    src/web/http_server.cpp
    src/web/api.cpp
    src/sdr/rtl_sdr_source.cpp
    src/sdr/rtl_tcp_source.cpp
    src/sdr/wav_file_source.cpp
    src/dsp/jfft.cpp
    src/util/log.cpp
    src/sat/image.cpp
    src/sat/image_store.cpp
    src/sat/lrpt_decoder.cpp
    src/sat/msumr.cpp
    src/sat/offline.cpp
    src/sat/psk_demod.cpp
    src/sat/reed_solomon.cpp
    src/sat/sat_receiver.cpp
    src/sat/sstv.cpp
    src/sat/viterbi.cpp
    src/sat/wav_reader.cpp
    ${UI_CPP}
)
target_include_directories(airbandscan PRIVATE src third_party ${RTLSDR_INCLUDE_DIRS})
target_link_directories(airbandscan PRIVATE ${RTLSDR_LIBRARY_DIRS})
target_compile_definitions(airbandscan PRIVATE _USE_MATH_DEFINES)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(airbandscan PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
target_link_libraries(airbandscan PRIVATE ${RTLSDR_LIBRARIES} Threads::Threads)
set(APP_VERSION "" CACHE STRING "Version string baked into the binary (default: src/version.h)")
if(APP_VERSION)
    target_compile_definitions(airbandscan PRIVATE AIRBANDSCAN_VERSION="${APP_VERSION}")
endif()

if(WITH_AIRSPY AND AIRSPY_LIBRARIES)
    message(STATUS "Airspy: ${AIRSPY_LIBRARIES}")
    target_sources(airbandscan PRIVATE src/sdr/airspy_source.cpp)
    target_compile_definitions(airbandscan PRIVATE HAS_AIRSPY=1)
    target_include_directories(airbandscan PRIVATE ${CMAKE_SOURCE_DIR}/third_party/airspy)
    target_link_libraries(airbandscan PRIVATE ${AIRSPY_LIBRARIES})
endif()
if(WITH_SDRPLAY AND SDRPLAY_INCLUDE_DIRS AND SDRPLAY_LIBRARIES)
    message(STATUS "SDRplay: ${SDRPLAY_LIBRARIES}")
    target_sources(airbandscan PRIVATE src/sdr/sdrplay_source.cpp)
    target_compile_definitions(airbandscan PRIVATE HAS_SDRPLAY=1)
    # Older API headers (e.g. 3.07) lack sdrplay_api_DeviceT::valid.
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_INCLUDES ${SDRPLAY_INCLUDE_DIRS})
    check_cxx_source_compiles("#include <sdrplay_api.h>
        int main() { sdrplay_api_DeviceT d{}; return d.valid; }" SDRPLAY_HAS_DEVICE_VALID)
    unset(CMAKE_REQUIRED_INCLUDES)
    if(SDRPLAY_HAS_DEVICE_VALID)
        target_compile_definitions(airbandscan PRIVATE SDRPLAY_HAS_DEVICE_VALID=1)
    endif()
    target_include_directories(airbandscan PRIVATE ${SDRPLAY_INCLUDE_DIRS})
    target_link_libraries(airbandscan PRIVATE ${SDRPLAY_LIBRARIES})
endif()
if(WITH_HACKRF AND HACKRF_INCLUDE_DIRS AND HACKRF_LIBRARIES)
    message(STATUS "HackRF: ${HACKRF_LIBRARIES}")
    target_sources(airbandscan PRIVATE src/sdr/hackrf_source.cpp)
    target_compile_definitions(airbandscan PRIVATE HAS_HACKRF=1)
    target_include_directories(airbandscan PRIVATE ${HACKRF_INCLUDE_DIRS})
    target_link_libraries(airbandscan PRIVATE ${HACKRF_LIBRARIES})
endif()
if(WITH_AIRSPYHF AND AIRSPYHF_INCLUDE_DIRS AND AIRSPYHF_LIBRARIES)
    message(STATUS "Airspy HF+: ${AIRSPYHF_LIBRARIES}")
    target_sources(airbandscan PRIVATE src/sdr/airspyhf_source.cpp)
    target_compile_definitions(airbandscan PRIVATE HAS_AIRSPYHF=1)
    target_include_directories(airbandscan PRIVATE ${AIRSPYHF_INCLUDE_DIRS})
    target_link_libraries(airbandscan PRIVATE ${AIRSPYHF_LIBRARIES})
endif()
if(WITH_PLUTO AND IIO_INCLUDE_DIRS AND IIO_LIBRARIES)
    message(STATUS "PlutoSDR (libiio): ${IIO_LIBRARIES}")
    target_sources(airbandscan PRIVATE src/sdr/pluto_source.cpp)
    target_compile_definitions(airbandscan PRIVATE HAS_PLUTO=1)
    if(EXISTS "${IIO_INCLUDE_DIRS}/iio/iio.h")
        target_compile_definitions(airbandscan PRIVATE IIO_V1=1)
    endif()
    target_include_directories(airbandscan PRIVATE ${IIO_INCLUDE_DIRS})
    target_link_libraries(airbandscan PRIVATE ${IIO_LIBRARIES})
endif()

if(WIN32)
    target_link_libraries(airbandscan PRIVATE ws2_32)
    target_compile_definitions(airbandscan PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    # Copy the MinGW runtime + SDR DLLs next to the exe so it runs standalone.
    get_filename_component(MINGW_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
    foreach(dll libgcc_s_seh-1.dll libwinpthread-1.dll libstdc++-6.dll
                librtlsdr.dll libusb-1.0.dll libmp3lame-0.dll libairspy.dll libhackrf.dll
                libairspyhf.dll libiio.dll libxml2-2.dll)
        if(EXISTS "${MINGW_BIN}/${dll}")
            add_custom_command(TARGET airbandscan POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MINGW_BIN}/${dll}" "$<TARGET_FILE_DIR:airbandscan>")
        endif()
    endforeach()
else()
    target_link_libraries(airbandscan PRIVATE ${CMAKE_DL_LIBS})
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.1)
        target_link_libraries(airbandscan PRIVATE stdc++fs)
    endif()
endif()

install(TARGETS airbandscan RUNTIME DESTINATION bin)

# ---------------------------------------------------------------------------
# Anti-jam (raised floor, quarantine): ninja -C build antijam_test && ./build/antijam_test
add_executable(antijam_test EXCLUDE_FROM_ALL
    tests/antijam_test.cpp src/engine/config.cpp src/engine/scanner.cpp src/engine/iq_tap.cpp src/engine/dataset_store.cpp src/engine/channel.cpp src/engine/freq_registry.cpp src/engine/quarantine.cpp src/engine/gain_guard.cpp
    src/engine/classifier.cpp src/engine/vad.cpp src/engine/digital.cpp src/engine/recording_store.cpp src/audio/audio_files.cpp
    src/sdr/rtl_sdr_source.cpp src/sdr/rtl_tcp_source.cpp src/sdr/wav_file_source.cpp src/dsp/jfft.cpp src/util/log.cpp)
target_include_directories(antijam_test PRIVATE src tests ${RTLSDR_INCLUDE_DIRS})
target_compile_definitions(antijam_test PRIVATE AIRBANDSCAN_SIM _USE_MATH_DEFINES)
target_link_libraries(antijam_test PRIVATE ${RTLSDR_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS})

# Tests (not built by default): ninja -C build hop_test && ./build/hop_test
# ---------------------------------------------------------------------------
add_executable(hop_test EXCLUDE_FROM_ALL
    tests/hop_test.cpp src/engine/quarantine.cpp src/engine/gain_guard.cpp src/engine/config.cpp src/engine/scanner.cpp src/engine/iq_tap.cpp src/engine/dataset_store.cpp src/engine/channel.cpp src/engine/freq_registry.cpp
    src/engine/classifier.cpp src/engine/vad.cpp src/engine/digital.cpp src/engine/recording_store.cpp src/audio/audio_files.cpp
    src/sdr/rtl_sdr_source.cpp src/sdr/rtl_tcp_source.cpp src/sdr/wav_file_source.cpp src/dsp/jfft.cpp src/util/log.cpp)
target_include_directories(hop_test PRIVATE src tests ${RTLSDR_INCLUDE_DIRS})
target_compile_definitions(hop_test PRIVATE AIRBANDSCAN_SIM _USE_MATH_DEFINES)
target_link_libraries(hop_test PRIVATE ${RTLSDR_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(hop_test PRIVATE ws2_32)
endif()

# HF through an upconverter, USB speech: ninja -C build ssb_test && ./build/ssb_test
add_executable(ssb_test EXCLUDE_FROM_ALL
    tests/ssb_test.cpp src/engine/quarantine.cpp src/engine/gain_guard.cpp src/engine/config.cpp src/engine/scanner.cpp src/engine/iq_tap.cpp src/engine/dataset_store.cpp src/engine/channel.cpp src/engine/freq_registry.cpp
    src/engine/classifier.cpp src/engine/vad.cpp src/engine/digital.cpp src/engine/recording_store.cpp src/audio/audio_files.cpp
    src/sdr/rtl_sdr_source.cpp src/sdr/rtl_tcp_source.cpp src/sdr/wav_file_source.cpp src/dsp/jfft.cpp src/util/log.cpp)
target_include_directories(ssb_test PRIVATE src tests ${RTLSDR_INCLUDE_DIRS})
target_compile_definitions(ssb_test PRIVATE AIRBANDSCAN_SIM _USE_MATH_DEFINES)
target_link_libraries(ssb_test PRIVATE ${RTLSDR_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS})

# Rotation, Keep flag and serial selection: ninja -C build store_test && ./build/store_test
add_executable(store_test EXCLUDE_FROM_ALL
    tests/store_test.cpp src/engine/recording_store.cpp src/audio/audio_files.cpp src/util/log.cpp)
target_include_directories(store_test PRIVATE src)
target_link_libraries(store_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# CSV lists and +-4 kHz matching: ninja -C build freq_registry_test && ./build/freq_registry_test
add_executable(freq_registry_test EXCLUDE_FROM_ALL
    tests/freq_registry_test.cpp src/engine/freq_registry.cpp src/util/log.cpp)
target_include_directories(freq_registry_test PRIVATE src)
target_link_libraries(freq_registry_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# Receiver sections of the config file: ninja -C build config_test && ./build/config_test
add_executable(config_test EXCLUDE_FROM_ALL tests/config_test.cpp src/engine/config.cpp src/sdr/rtl_tcp_source.cpp src/util/log.cpp)
target_include_directories(config_test PRIVATE src)
target_link_libraries(config_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# modulation = auto / cw: ninja -C build modulation_test && ./build/modulation_test
add_executable(modulation_test EXCLUDE_FROM_ALL tests/modulation_test.cpp src/engine/config.cpp src/engine/freq_registry.cpp src/sdr/rtl_tcp_source.cpp src/util/log.cpp)
target_include_directories(modulation_test PRIVATE src)
target_link_libraries(modulation_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# Dataset capture prototype (raw IQ side listener): ninja -C build iq_tap_test && ./build/iq_tap_test
add_executable(iq_tap_test EXCLUDE_FROM_ALL tests/iq_tap_test.cpp src/engine/iq_tap.cpp)
target_include_directories(iq_tap_test PRIVATE src)
target_link_libraries(iq_tap_test PRIVATE Threads::Threads)

# Dataset capture: quarantine and privacy gate: ninja -C build dataset_test && ./build/dataset_test
add_executable(dataset_test EXCLUDE_FROM_ALL
    tests/dataset_test.cpp src/engine/quarantine.cpp src/engine/gain_guard.cpp src/engine/config.cpp src/engine/scanner.cpp src/engine/iq_tap.cpp src/engine/dataset_store.cpp src/engine/channel.cpp src/engine/freq_registry.cpp
    src/engine/classifier.cpp src/engine/vad.cpp src/engine/digital.cpp src/engine/recording_store.cpp src/audio/audio_files.cpp
    src/sdr/rtl_sdr_source.cpp src/sdr/rtl_tcp_source.cpp src/sdr/wav_file_source.cpp src/dsp/jfft.cpp src/util/log.cpp)
target_include_directories(dataset_test PRIVATE src tests ${RTLSDR_INCLUDE_DIRS})
target_compile_definitions(dataset_test PRIVATE AIRBANDSCAN_SIM _USE_MATH_DEFINES)
target_link_libraries(dataset_test PRIVATE ${RTLSDR_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS})

# Classifier features on synthetic audio: ninja -C build classifier_test && ./build/classifier_test
add_executable(classifier_test EXCLUDE_FROM_ALL tests/classifier_test.cpp src/engine/classifier.cpp)
target_include_directories(classifier_test PRIVATE src)

# RF Analytics Hub push (fake Hub): ninja -C build hub_test && ./build/hub_test
add_executable(hub_test EXCLUDE_FROM_ALL tests/hub_test.cpp src/notify/hub.cpp src/engine/config.cpp src/sdr/rtl_tcp_source.cpp src/util/log.cpp)
target_include_directories(hub_test PRIVATE src third_party)
target_link_libraries(hub_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# Telegram pieces (filter, caption, quoting, spectrogram, fake server): ninja -C build telegram_test && ./build/telegram_test
add_executable(telegram_test EXCLUDE_FROM_ALL tests/telegram_test.cpp src/notify/telegram.cpp src/engine/freq_registry.cpp
    src/engine/recording_store.cpp src/engine/config.cpp src/sdr/rtl_tcp_source.cpp src/sat/image.cpp src/util/log.cpp src/audio/audio_files.cpp)
target_include_directories(telegram_test PRIVATE src third_party)
target_link_libraries(telegram_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# Icecast streamer (helpers + fake server): ninja -C build icecast_test && ./build/icecast_test
add_executable(icecast_test EXCLUDE_FROM_ALL tests/icecast_test.cpp src/notify/icecast.cpp src/engine/freq_registry.cpp
    src/engine/config.cpp src/sdr/rtl_tcp_source.cpp src/util/log.cpp src/audio/audio_files.cpp)
target_include_directories(icecast_test PRIVATE src third_party)
target_link_libraries(icecast_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# Built-in VAD on synthetic audio: ninja -C build vad_test && ./build/vad_test
add_executable(vad_test EXCLUDE_FROM_ALL tests/vad_test.cpp src/engine/vad.cpp)
target_include_directories(vad_test PRIVATE src)

# Export profiles with a fake Telegram Bot API: ninja -C build export_test && ./build/export_test
add_executable(export_test EXCLUDE_FROM_ALL tests/export_test.cpp src/export/exporter.cpp src/export/zip_writer.cpp
    src/notify/telegram.cpp src/engine/freq_registry.cpp src/engine/config.cpp src/engine/recording_store.cpp
    src/audio/audio_files.cpp src/sdr/rtl_tcp_source.cpp src/sat/image.cpp src/util/log.cpp)
target_include_directories(export_test PRIVATE src third_party)
target_link_libraries(export_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# ADS-B monitor (aircraft.json of an external decoder): ninja -C build adsb_test && ./build/adsb_test
add_executable(adsb_test EXCLUDE_FROM_ALL tests/adsb_test.cpp src/adsb/adsb.cpp src/engine/config.cpp src/util/log.cpp src/sdr/rtl_tcp_source.cpp)
target_include_directories(adsb_test PRIVATE src third_party)
target_link_libraries(adsb_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# Digital shape measurement and class guess: ninja -C build digital_test && ./build/digital_test
add_executable(digital_test EXCLUDE_FROM_ALL tests/digital_test.cpp src/engine/digital.cpp)
target_include_directories(digital_test PRIVATE src)
