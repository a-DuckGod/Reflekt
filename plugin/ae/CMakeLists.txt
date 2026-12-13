# After Effects output module (Reflekt.aex): an AEGP plug-in that registers an AEIO output
# module, so Reflekt scenes appear as a Format in AE's Output Module Settings.
#
# reflekt_ae_host is everything that doesn't need Adobe's SDK (core loading, scenes, the
# options window, frame/sound conversion and the export). It is built on every Windows build,
# so GitHub's runners compile it; ae_bridge is also tested in reflekt-tests.
# The SDK layer (aeio_main.cpp + the PiPL resource) is built only when the After Effects SDK
# is present: Adobe's SDK isn't redistributable. Point REFLEKT_AE_SDK at your copy (the
# folder that holds "Examples"). See docs/after-effects.md.

add_library(reflekt_ae_host STATIC
  src/ae_bridge.cpp
  src/ae_host.cpp
  src/ae_dialog.cpp)
target_include_directories(reflekt_ae_host PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/third_party
  ${CMAKE_BINARY_DIR}/generated)
# reflekt_loader.h binds to reflekt_core.dll at run time: nothing links the core.
target_compile_definitions(reflekt_ae_host PUBLIC NOMINMAX)
target_link_libraries(reflekt_ae_host PUBLIC shell32 advapi32 user32 ole32)
# Adobe asks for the dynamic CRT (/MD), as for the Premiere plug-in.
set_property(TARGET reflekt_ae_host PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

set(REFLEKT_AE_SDK "${CMAKE_SOURCE_DIR}/third_party/ae-sdk" CACHE PATH "After Effects SDK root (the folder with Examples)")
set(_ae "${REFLEKT_AE_SDK}/Examples")
if(NOT EXISTS "${_ae}/Headers/AE_IO.h")
  message(STATUS "After Effects SDK not found at ${REFLEKT_AE_SDK}; building the After Effects module without its SDK layer")
  return()
endif()

# The PiPL resource: preprocess the .r, compile it with Adobe's PiPLtool, preprocess again
# into an .rc (the steps of the SDK's own sample projects).
set(_pipl_r "${CMAKE_CURRENT_SOURCE_DIR}/src/ReflektAE_PiPL.r")
set(_pipl_rr "${CMAKE_CURRENT_BINARY_DIR}/ReflektAE_PiPL.rr")
set(_pipl_rrc "${CMAKE_CURRENT_BINARY_DIR}/ReflektAE_PiPL.rrc")
set(_pipl_rc "${CMAKE_CURRENT_BINARY_DIR}/ReflektAE_PiPL.rc")
find_program(REFLEKT_AE_PIPLTOOL PiPLtool PATHS "${_ae}/Resources" NO_DEFAULT_PATH)
if(NOT REFLEKT_AE_PIPLTOOL)
  message(FATAL_ERROR "PiPLtool.exe not found in ${_ae}/Resources")
endif()
set(_cl "${CMAKE_CXX_COMPILER}")
add_custom_command(
  OUTPUT "${_pipl_rc}"
  COMMAND ${CMAKE_COMMAND} -DCMD=${_cl} "-DARGS=/nologo;/I;${_ae}/Headers;/EP;${_pipl_r}" -DOUT=${_pipl_rr}
          -P ${CMAKE_SOURCE_DIR}/cmake/run_to_file.cmake
  COMMAND "${REFLEKT_AE_PIPLTOOL}" "${_pipl_rr}" "${_pipl_rrc}"
  COMMAND ${CMAKE_COMMAND} -DCMD=${_cl} "-DARGS=/nologo;/D;MSWindows;/EP;${_pipl_rrc}" -DOUT=${_pipl_rc}
          -P ${CMAKE_SOURCE_DIR}/cmake/run_to_file.cmake
  DEPENDS "${_pipl_r}" "${CMAKE_SOURCE_DIR}/cmake/run_to_file.cmake"
  COMMENT "Building the After Effects PiPL resource"
  VERBATIM)

add_library(reflekt_ae SHARED
  src/aeio_main.cpp
  "${_ae}/Util/AEGP_SuiteHandler.cpp"
  "${_ae}/Util/MissingSuiteError.cpp"
  "${_pipl_rc}")
set_target_properties(reflekt_ae PROPERTIES
  OUTPUT_NAME "${REFLEKT_PRODUCT_NAME}"
  SUFFIX ".aex"
  PREFIX "")
target_include_directories(reflekt_ae PRIVATE "${_ae}/Headers" "${_ae}/Headers/SP" "${_ae}/Util")
target_compile_definitions(reflekt_ae PRIVATE MSWindows WIN32 _WINDOWS)
# The SDK headers are not warning-clean.
target_compile_options(reflekt_ae PRIVATE /external:I "${_ae}" /external:W0)
target_link_libraries(reflekt_ae PRIVATE reflekt_ae_host)
set_property(TARGET reflekt_ae PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
add_dependencies(reflekt_ae reflekt_core)
