# Premiere Pro / Adobe Media Encoder exporter (.prm).
# The Adobe SDK is not redistributable: point REFLEKT_PREMIERE_SDK at your copy.
set(REFLEKT_PREMIERE_SDK "${CMAKE_SOURCE_DIR}/third_party/premiere-sdk-26.0" CACHE PATH "Premiere Pro C++ SDK root")
if(NOT EXISTS "${REFLEKT_PREMIERE_SDK}/Examples/Headers/PrSDKExport.h")
  message(STATUS "Premiere SDK not found at ${REFLEKT_PREMIERE_SDK}; skipping the Premiere plug-in")
  return()
endif()

add_library(reflekt_premiere SHARED
  src/plugin_main.cpp
  src/params.cpp
  src/render.cpp
  src/remote.cpp
  src/host.cpp
)
set_target_properties(reflekt_premiere PROPERTIES
  OUTPUT_NAME "${REFLEKT_PRODUCT_NAME}"
  SUFFIX ".prm"
  PREFIX "")
target_include_directories(reflekt_premiere PRIVATE
  "${REFLEKT_PREMIERE_SDK}/Examples/Headers"
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/third_party
  ${CMAKE_BINARY_DIR}/generated)
# PRWIN_ENV selects the Windows branches of the SDK headers. The SDK headers
# are not /W4-clean, so warnings from them are silenced via /external.
target_compile_definitions(reflekt_premiere PRIVATE PRWIN_ENV MSWindows)
target_compile_options(reflekt_premiere PRIVATE /external:I "${REFLEKT_PREMIERE_SDK}/Examples/Headers" /external:W0)
target_link_libraries(reflekt_premiere PRIVATE shell32 advapi32 user32)
# Adobe asks for the dynamic CRT (/MD) to avoid exhausting fiber-local storage in the host.
set_property(TARGET reflekt_premiere PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
add_dependencies(reflekt_premiere reflekt_core)

# Mock Premiere host that loads the real Reflekt.prm (see tests/prm_host).
if(REFLEKT_BUILD_TESTS)
  add_executable(reflekt-prm-harness ${CMAKE_SOURCE_DIR}/tests/prm_host/mock_host.cpp)
  target_include_directories(reflekt-prm-harness PRIVATE "${REFLEKT_PREMIERE_SDK}/Examples/Headers")
  target_compile_definitions(reflekt-prm-harness PRIVATE PRWIN_ENV MSWindows)
  target_compile_options(reflekt-prm-harness PRIVATE /external:I "${REFLEKT_PREMIERE_SDK}/Examples/Headers" /external:W0)
  add_dependencies(reflekt-prm-harness reflekt_premiere)
endif()
