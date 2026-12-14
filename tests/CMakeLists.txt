add_executable(reflekt-tests
  test_main.cpp
  test_scene.cpp
  test_tokens_store.cpp
  test_validate.cpp
  test_library.cpp
  test_encode.cpp
  test_transcode.cpp
  test_errors.cpp
  test_vuya420.cpp
  test_frame_pool.cpp
  test_superwhite.cpp
  test_robustness.cpp
  test_streaming.cpp
  test_audio_tracks.cpp
  test_selftest.cpp
  helpers.cpp
  ${CMAKE_SOURCE_DIR}/cli/synth.cpp
  ${CMAKE_SOURCE_DIR}/cli/selftest.cpp
  ${CMAKE_SOURCE_DIR}/cli/zipwriter.cpp
  ${CMAKE_SOURCE_DIR}/cli/loudness.cpp
)
target_link_libraries(reflekt-tests PRIVATE reflekt_core_static "$<$<PLATFORM_ID:Windows>:ws2_32;dxgi;version;shell32;ole32>")
reflekt_link_ffmpeg(reflekt-tests)
# plugin/src for audio_tracks.h, the plug-in's SDK-free track split
target_include_directories(reflekt-tests PRIVATE ${CMAKE_SOURCE_DIR}/cli ${CMAKE_SOURCE_DIR}/third_party ${CMAKE_SOURCE_DIR}/plugin/src ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(reflekt-tests PRIVATE
  REFLEKT_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
  REFLEKT_FFPROBE="${REFLEKT_FFMPEG_DIR}/bin/ffprobe${CMAKE_EXECUTABLE_SUFFIX}"
  REFLEKT_FFMPEG_EXE="${REFLEKT_FFMPEG_DIR}/bin/ffmpeg${CMAKE_EXECUTABLE_SUFFIX}"
  REFLEKT_TEST_OUT="${CMAKE_BINARY_DIR}/test-out")
add_test(NAME reflekt-tests COMMAND reflekt-tests)
# The After Effects output module's SDK-free part (Adobe's SDK isn't needed to test it).
target_sources(reflekt-tests PRIVATE test_ae_bridge.cpp ${CMAKE_SOURCE_DIR}/plugin/ae/src/ae_bridge.cpp)
if(NOT WIN32)
  return()  # the POSIX build is the core and its tests, for the sanitizers
endif()
# The tests load FFmpeg from <bin>/ffmpeg, which reflekt_core's post-build step stages.
add_dependencies(reflekt-tests reflekt_core)

# Loads a foreign FFmpeg 8 first, then reflekt_core (the M2 DLL-clash scenario).
add_executable(reflekt-clash-test clash_test.cpp)
target_include_directories(reflekt-clash-test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_dependencies(reflekt-clash-test reflekt_core)
set(REFLEKT_FOREIGN_FFMPEG "C:/Program Files/FFmpeg 8" CACHE PATH "Another FFmpeg 8 shared build for the clash test")
add_test(NAME reflekt-clash-test COMMAND reflekt-clash-test "$<TARGET_FILE_DIR:reflekt_core>" "${REFLEKT_FOREIGN_FFMPEG}")
set_tests_properties(reflekt-clash-test PROPERTIES SKIP_RETURN_CODE 77)

# M5 soak / leak check (not part of ctest: it runs for minutes). reflekt-soak [iterations]
add_executable(reflekt-soak soak.cpp helpers.cpp ${CMAKE_SOURCE_DIR}/cli/synth.cpp)
target_link_libraries(reflekt-soak PRIVATE reflekt_core_static ws2_32 psapi)
reflekt_link_ffmpeg(reflekt-soak)
target_include_directories(reflekt-soak PRIVATE ${CMAKE_SOURCE_DIR}/cli ${CMAKE_SOURCE_DIR}/third_party ${CMAKE_SOURCE_DIR}/tests)
target_compile_definitions(reflekt-soak PRIVATE
  REFLEKT_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
  REFLEKT_FFPROBE="${REFLEKT_FFMPEG_DIR}/bin/ffprobe.exe"
  REFLEKT_FFMPEG_EXE="${REFLEKT_FFMPEG_DIR}/bin/ffmpeg.exe"
  REFLEKT_TEST_OUT="${CMAKE_BINARY_DIR}/test-out")
add_dependencies(reflekt-soak reflekt_core)
