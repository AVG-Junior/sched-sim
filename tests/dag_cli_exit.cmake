# Exit codes of dag_cli: 0 on success, 1 (not a crash) on every error.
# Usage: cmake -DCLI=<exe> -DDATA=<dir> -DOUT=<dir> -P dag_cli_exit.cmake
foreach(var CLI DATA OUT)
  if(NOT DEFINED ${var})
    message(FATAL_ERROR "dag_cli_exit: -D${var}=... is required")
  endif()
endforeach()

function(expect code)
  execute_process(COMMAND "${CLI}" ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT rc STREQUAL "${code}")
    message(SEND_ERROR "dag_cli ${ARGN}: exit ${rc}, expected ${code}\n${out}${err}")
  endif()
endfunction()

set(example "${DATA}/heft_paper_10nodes.dag")
set(saved "${OUT}/dag_cli_exit.dag")
file(REMOVE "${saved}")

expect(0 inspect "${example}")
expect(0 inspect "${example}" --bw 2)
expect(1 inspect "${example}" --bw 0)
expect(1 inspect "${example}" --bw -1)
expect(1 inspect "${OUT}/no_such_file.dag")

expect(0 heft)
expect(0 random -v 20)
expect(0 gaussian -m 4)
expect(0 fft -n 4)
expect(0 main -v 20 -o "${saved}")
expect(0 inspect "${saved}")
file(REMOVE "${saved}")

expect(1 main -v 2147483647)
expect(1 random -v 2147483647 --virtual)
