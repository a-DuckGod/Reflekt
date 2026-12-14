add_executable(reflekt-cli main.cpp synth.cpp selftest.cpp zipwriter.cpp loudness.cpp)
# dxgi + version: the self-test's graphics driver and Adobe app versions; shell32 + ole32: the Desktop folder
target_link_libraries(reflekt-cli PRIVATE reflekt_core dxgi version shell32 ole32)
target_include_directories(reflekt-cli PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/third_party ${CMAKE_BINARY_DIR}/generated)
# The built-in presets when the self-test runs from a build tree (an install has <app>\library).
target_compile_definitions(reflekt-cli PRIVATE REFLEKT_SOURCE_LIBRARY="${CMAKE_SOURCE_DIR}/library")

# The core in a process of its own, for host plug-ins (see include/reflekt/encoder_ipc.h).
add_executable(reflekt-encoder encoder_main.cpp)
target_link_libraries(reflekt-encoder PRIVATE reflekt_core)
target_include_directories(reflekt-encoder PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/third_party ${CMAKE_BINARY_DIR}/generated)
