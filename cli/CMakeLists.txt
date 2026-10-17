add_executable(reflekt-cli main.cpp synth.cpp)
target_link_libraries(reflekt-cli PRIVATE reflekt_core)
target_include_directories(reflekt-cli PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_BINARY_DIR}/generated)
