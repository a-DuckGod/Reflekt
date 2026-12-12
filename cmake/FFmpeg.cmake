# Imported targets for a prebuilt FFmpeg shared build, renamed to Reflekt-private
# DLL names (see scripts/rename-ffmpeg.ps1), plus a helper that links them with
# delay-loading so reflekt_core decides at runtime which folder to load from and
# checks the ABI before any FFmpeg code runs.

set(_ff_libs avutil swresample swscale avcodec avformat avfilter)
set(_ff_private_avutil rkutil)
set(_ff_private_swresample rkresample)
set(_ff_private_swscale rkscale)
set(_ff_private_avcodec rkcodec)
set(_ff_private_avformat rkformat)
set(_ff_private_avfilter rkfilter)

file(STRINGS "${REFLEKT_FFMPEG_DIR}/include/libavcodec/version_major.h" _major
     REGEX "#define LIBAVCODEC_VERSION_MAJOR")
string(REGEX MATCH "[0-9]+" REFLEKT_AVCODEC_MAJOR "${_major}")
if(NOT REFLEKT_AVCODEC_MAJOR EQUAL 62)
  message(FATAL_ERROR "Reflekt targets FFmpeg 8.x (libavcodec 62); found ${REFLEKT_AVCODEC_MAJOR}")
endif()

if(NOT WIN32)
  # POSIX (the sanitizer builds): the shared libraries linked the usual way, found through
  # the build's rpath; no renaming and no delay-loading.
  foreach(lib IN LISTS _ff_libs)
    find_library(_so_${lib} NAMES ${lib} PATHS "${REFLEKT_FFMPEG_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
    add_library(FFmpeg::${lib} SHARED IMPORTED)
    set_target_properties(FFmpeg::${lib} PROPERTIES
      IMPORTED_LOCATION "${_so_${lib}}"
      INTERFACE_INCLUDE_DIRECTORIES "${REFLEKT_FFMPEG_DIR}/include")
  endforeach()
  set(CMAKE_BUILD_RPATH "${REFLEKT_FFMPEG_DIR}/lib")
  message(STATUS "FFmpeg: ${REFLEKT_FFMPEG_DIR} (libavcodec ${REFLEKT_AVCODEC_MAJOR}), linked directly")
  function(reflekt_link_ffmpeg target)
    foreach(lib IN LISTS _ff_libs)
      target_link_libraries(${target} PRIVATE FFmpeg::${lib})
    endforeach()
  endfunction()
  function(reflekt_stage_ffmpeg target)
  endfunction()
  return()
endif()

# ---- private copy with renamed, import-patched DLLs ----
set(REFLEKT_FFMPEG_PRIVATE_DIR "${CMAKE_BINARY_DIR}/ffmpeg-private")
file(GLOB _src_dlls "${REFLEKT_FFMPEG_DIR}/bin/*.dll")
set(_stamp "${REFLEKT_FFMPEG_PRIVATE_DIR}/.stamp")
set(_need_rename TRUE)
if(EXISTS "${_stamp}")
  set(_need_rename FALSE)
  foreach(d IN LISTS _src_dlls)
    if("${d}" IS_NEWER_THAN "${_stamp}")
      set(_need_rename TRUE)
    endif()
  endforeach()
endif()
if(_need_rename)
  find_program(_pwsh NAMES pwsh powershell REQUIRED)
  execute_process(
    COMMAND "${_pwsh}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_SOURCE_DIR}/scripts/rename-ffmpeg.ps1"
            -Source "${REFLEKT_FFMPEG_DIR}/bin" -Dest "${REFLEKT_FFMPEG_PRIVATE_DIR}"
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "Renaming the FFmpeg DLLs failed:\n${_out}\n${_err}")
  endif()
  file(TOUCH "${_stamp}")
endif()

set(REFLEKT_FFMPEG_DLLS "")
foreach(lib IN LISTS _ff_libs)
  file(GLOB _dll "${REFLEKT_FFMPEG_DIR}/bin/${lib}-*.dll")
  if(NOT _dll)
    message(FATAL_ERROR "FFmpeg '${lib}' not found under ${REFLEKT_FFMPEG_DIR}/bin (a 'shared' build is required).")
  endif()
  list(GET _dll 0 _dll)
  get_filename_component(_dll_stem "${_dll}" NAME_WE)                  # avcodec-62
  string(REPLACE "${lib}-" "${_ff_private_${lib}}-" _priv_stem "${_dll_stem}")  # rkcodec-62
  set(_priv_dll "${REFLEKT_FFMPEG_PRIVATE_DIR}/${_priv_stem}.dll")
  if(NOT EXISTS "${_priv_dll}")
    message(FATAL_ERROR "missing ${_priv_dll}; delete ${_stamp} and reconfigure")
  endif()

  # MSVC import library from the shipped .def, bound to the *private* DLL name.
  # (MinGW-made import libs also silently defeat /DELAYLOAD, so we always regenerate.)
  set(_def "${REFLEKT_FFMPEG_DIR}/lib/${_dll_stem}.def")
  if(NOT EXISTS "${_def}")
    message(FATAL_ERROR "${_def} not found; Reflekt needs the .def files of the FFmpeg build")
  endif()
  set(_implib "${CMAKE_BINARY_DIR}/ffmpeg-implib/${lib}.lib")
  if(NOT EXISTS "${_implib}" OR "${_def}" IS_NEWER_THAN "${_implib}" OR _need_rename)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/ffmpeg-implib")
    execute_process(
      COMMAND "${CMAKE_AR}" /nologo /machine:x64 "/def:${_def}" "/name:${_priv_stem}.dll" "/out:${_implib}"
      RESULT_VARIABLE _rc OUTPUT_QUIET)
    if(NOT _rc EQUAL 0)
      message(FATAL_ERROR "Could not create an MSVC import library for ${_priv_stem}.dll")
    endif()
  endif()

  add_library(FFmpeg::${lib} SHARED IMPORTED)
  set_target_properties(FFmpeg::${lib} PROPERTIES
    IMPORTED_LOCATION "${_priv_dll}"
    IMPORTED_IMPLIB "${_implib}"
    INTERFACE_INCLUDE_DIRECTORIES "${REFLEKT_FFMPEG_DIR}/include")
  list(APPEND REFLEKT_FFMPEG_DLLS "${_priv_dll}")
  set(REFLEKT_FFMPEG_DLLNAME_${lib} "${_priv_stem}.dll")
endforeach()
message(STATUS "FFmpeg: ${REFLEKT_FFMPEG_DIR} (libavcodec ${REFLEKT_AVCODEC_MAJOR}), private DLLs in ${REFLEKT_FFMPEG_PRIVATE_DIR}")

function(reflekt_link_ffmpeg target)
  foreach(lib IN LISTS _ff_libs)
    target_link_libraries(${target} PRIVATE FFmpeg::${lib})
    if(MSVC)
      target_link_options(${target} PRIVATE "/DELAYLOAD:${REFLEKT_FFMPEG_DLLNAME_${lib}}")
    endif()
  endforeach()
  if(MSVC)
    target_link_libraries(${target} PRIVATE delayimp)
  endif()
endfunction()

# Copy the private FFmpeg DLLs to <bin>/ffmpeg, the layout of an installed build.
function(reflekt_stage_ffmpeg target)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/ffmpeg"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${REFLEKT_FFMPEG_DLLS} "$<TARGET_FILE_DIR:${target}>/ffmpeg"
    COMMAND_EXPAND_LISTS)
endfunction()
