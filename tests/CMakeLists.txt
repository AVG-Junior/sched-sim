add_executable(test_smoke test_smoke.c)
target_link_libraries(test_smoke PRIVATE schedsim sched_flags)
add_test(NAME smoke COMMAND test_smoke)
set_tests_properties(smoke PROPERTIES LABELS "unit")

# Pending acceptance tests. They exit 77 => reported as "Skipped" (visible in
# ctest output), never as a silent pass. Replace each with the real test when
# its dependency lands (see README "Pending gates").
function(sched_pending name label reason)
  add_test(NAME ${name} COMMAND sh -c "echo 'PENDING: ${reason}'; exit 77")
  set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77 LABELS "${label}")
endfunction()

sched_pending(regression_heft80 regression "HEFT example sigma=0 -> makespan 80 (needs A DAG file + D schedule table)")
sched_pending(determinism determinism "same seed bit-identical across -O0/-O2 (needs engine main loop)")
sched_pending(bounds_check bounds "makespan >= max(critical path, work/rate) (needs engine main loop)")
