cmake_minimum_required(VERSION 3.25)

include(cmake/Product.cmake)
project(Reflekt VERSION ${REFLEKT_VERSION} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

option(REFLEKT_BUILD_TESTS "Build unit and integration tests" ON)
option(REFLEKT_BUILD_CLI "Build reflekt-cli" ON)
# AddressSanitizer build for M5 leak/memory checks (use a separate build folder:
#   cmake -S . -B build-asan -G Ninja -DREFLEKT_ASAN=ON -DREFLEKT_BUILD_STUDIO=OFF -DREFLEKT_BUILD_PREMIERE=OFF)
option(REFLEKT_ASAN "Build with AddressSanitizer (MSVC /fsanitize=address)" OFF)
if(REFLEKT_ASAN)
  add_compile_options(/fsanitize=address /Zi)
  add_link_options(/INCREMENTAL:NO /DEBUG)
endif()
if(REFLEKT_BUILD_TESTS)
  enable_testing()  # before any add_subdirectory that registers tests (studio/)
endif()

set(REFLEKT_FFMPEG_DIR "${CMAKE_SOURCE_DIR}/third_party/ffmpeg" CACHE PATH
    "FFmpeg 8.x shared build (bin/, include/, lib/)")

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
else()
  # The POSIX build (Linux, core and its tests only) exists for ThreadSanitizer and
  # LeakSanitizer runs in CI. The frame converters use SSE4.1, which MSVC allows without a flag.
  add_compile_options(-Wall -msse4.1)
  set(REFLEKT_SANITIZE "" CACHE STRING "Clang/GCC sanitizer for the POSIX build: thread, address (includes leak) or empty")
  if(REFLEKT_SANITIZE)
    add_compile_options(-fsanitize=${REFLEKT_SANITIZE} -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${REFLEKT_SANITIZE})
  endif()
  # libFuzzer targets (tests/fuzz) for what Reflekt reads from outside: preset files and
  # the values filled into post-processing commands. Clang only; everything is built with
  # coverage for the fuzzer plus AddressSanitizer and UndefinedBehaviorSanitizer.
  option(REFLEKT_FUZZ "Build the libFuzzer targets in tests/fuzz (Clang, POSIX)" OFF)
  if(REFLEKT_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      message(FATAL_ERROR "REFLEKT_FUZZ needs Clang (libFuzzer)")
    endif()
    add_compile_options(-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
  endif()
endif()

configure_file(cmake/product_config.h.in ${CMAKE_BINARY_DIR}/generated/reflekt/product_config.h @ONLY)

include(cmake/FFmpeg.cmake)

add_subdirectory(core)
option(REFLEKT_BUILD_STUDIO "Build Reflekt Studio (needs Qt 6.8)" ON)
set(REFLEKT_QT_DIR "${CMAKE_SOURCE_DIR}/third_party/qt/6.8.3/msvc2022_64" CACHE PATH "Qt 6 kit (contains lib/cmake/Qt6)")
if(REFLEKT_BUILD_STUDIO)
  list(APPEND CMAKE_PREFIX_PATH "${REFLEKT_QT_DIR}")
  find_package(Qt6 6.8 QUIET COMPONENTS Quick QuickControls2 Gui Concurrent Network Test LinguistTools)
  if(Qt6_FOUND)
    # Studio's and Transcode's windeployqt steps write the same files into bin/: one at a time
    # (in parallel they collide: "Cannot create ...\qml\QtQuick\Controls\...").
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS qt_deploy=1)
    add_subdirectory(ui)
    add_subdirectory(studio)
    add_subdirectory(transcode)
  else()
    message(STATUS "Qt 6.8 not found at ${REFLEKT_QT_DIR}; skipping Reflekt Studio")
  endif()
endif()

option(REFLEKT_BUILD_PREMIERE "Build the Premiere Pro / Media Encoder exporter" ON)
if(REFLEKT_BUILD_PREMIERE AND WIN32)
  add_subdirectory(plugin)
endif()
# After Effects output module (plugin/ae). Without Adobe's AE SDK only its SDK-free part builds.
option(REFLEKT_BUILD_AFTER_EFFECTS "Build the After Effects output module" ON)
if(REFLEKT_BUILD_AFTER_EFFECTS AND WIN32)
  add_subdirectory(plugin/ae)
endif()
if(REFLEKT_BUILD_CLI)
  add_subdirectory(cli)
endif()
if(REFLEKT_BUILD_TESTS)
  add_subdirectory(tests)
endif()
if(REFLEKT_FUZZ)
  add_subdirectory(tests/fuzz)
endif()
