# libFuzzer targets: configure with -DREFLEKT_FUZZ=ON and Clang (see README.md here).
foreach(name fuzz_scene fuzz_command_tokens)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE reflekt_core_static)
  target_link_options(${name} PRIVATE -fsanitize=fuzzer)
  reflekt_link_ffmpeg(${name})
endforeach()
