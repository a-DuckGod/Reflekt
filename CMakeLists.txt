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

set(REFLEKT_FFMPEG_DIR "${CMAKE_SOURCE_DIR}/third_party/ffmpeg" CACHE PATH
    "FFmpeg 8.x shared build (bin/, include/, lib/)")

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
endif()

configure_file(cmake/product_config.h.in ${CMAKE_BINARY_DIR}/generated/reflekt/product_config.h @ONLY)

include(cmake/FFmpeg.cmake)

add_subdirectory(core)
option(REFLEKT_BUILD_PREMIERE "Build the Premiere Pro / Media Encoder exporter" ON)
if(REFLEKT_BUILD_PREMIERE AND WIN32)
  add_subdirectory(plugin)
endif()
if(REFLEKT_BUILD_CLI)
  add_subdirectory(cli)
endif()
if(REFLEKT_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
