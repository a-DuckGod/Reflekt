add_executable(reflekt-cli main.cpp synth.cpp oop_client.cpp)
target_link_libraries(reflekt-cli PRIVATE reflekt_core)
target_include_directories(reflekt-cli PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/third_party ${CMAKE_BINARY_DIR}/generated)

# The core in a process of its own, for host plug-ins (see include/reflekt/encoder_ipc.h).
add_executable(reflekt-encoder encoder_main.cpp)
target_link_libraries(reflekt-encoder PRIVATE reflekt_core)
target_include_directories(reflekt-encoder PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/third_party ${CMAKE_BINARY_DIR}/generated)
