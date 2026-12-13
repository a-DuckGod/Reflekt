set(REFLEKT_CORE_SOURCES
  src/api.cpp
  src/ffload.cpp
  src/log.cpp
  src/scene.cpp
  src/validate.cpp
  src/fallback.cpp
  src/probe.cpp
  src/export.cpp
  src/frames.cpp
  src/vuya420.cpp
  src/store.cpp
  src/tokens.cpp
  src/postprocess.cpp
  src/trust.cpp
  src/transcode.cpp
)

function(reflekt_core_common target)
  target_include_directories(${target}
    PUBLIC  ${CMAKE_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${CMAKE_BINARY_DIR}/generated
            ${CMAKE_SOURCE_DIR}/third_party)
  reflekt_link_ffmpeg(${target})
  if(WIN32)
    target_link_libraries(${target} PRIVATE dxgi shell32 ole32 advapi32)
  else()
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
  endif()
endfunction()

# The DLL every host loads.
add_library(reflekt_core SHARED ${REFLEKT_CORE_SOURCES})
target_compile_definitions(reflekt_core PRIVATE REFLEKT_CORE_BUILD)
reflekt_core_common(reflekt_core)
reflekt_stage_ffmpeg(reflekt_core)

# Same sources as a static library so unit tests can reach C++ internals.
add_library(reflekt_core_static STATIC ${REFLEKT_CORE_SOURCES})
target_compile_definitions(reflekt_core_static PUBLIC REFLEKT_CORE_STATIC)
reflekt_core_common(reflekt_core_static)
target_include_directories(reflekt_core_static PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
                                                      ${CMAKE_BINARY_DIR}/generated
                                                      ${CMAKE_SOURCE_DIR}/third_party)
