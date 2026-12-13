# Runs CMD with ARGS (a ;-list) and writes its standard output to OUT: a portable form of
# "cmd args > out" for custom commands (used for the After Effects PiPL resource).
execute_process(COMMAND ${CMD} ${ARGS} OUTPUT_FILE ${OUT} RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "${CMD} failed (${rc})")
endif()
