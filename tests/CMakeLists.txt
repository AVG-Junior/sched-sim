add_executable(test_smoke test_smoke.c)
target_link_libraries(test_smoke PRIVATE schedsim sched_b_stub sched_flags)
add_test(NAME smoke COMMAND test_smoke)
set_tests_properties(smoke PROPERTIES LABELS "unit")

add_executable(test_heap test_heap.c)
target_include_directories(test_heap PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_heap PRIVATE schedsim sched_flags)
add_test(NAME heap COMMAND test_heap)
set_tests_properties(heap PROPERTIES LABELS "unit")

add_executable(test_engine_rr test_engine_rr.c)
target_link_libraries(test_engine_rr PRIVATE schedsim sched_flags)
add_test(NAME engine_rr COMMAND test_engine_rr)
set_tests_properties(engine_rr PROPERTIES LABELS "unit")

add_executable(test_heft_example test_heft_example.c)
target_link_libraries(test_heft_example PRIVATE schedsim sched_flags)
target_compile_definitions(test_heft_example PRIVATE SCHED_EXPECTED_DIR="${CMAKE_CURRENT_SOURCE_DIR}/expected")
add_test(NAME regression_heft80 COMMAND test_heft_example)
set_tests_properties(regression_heft80 PROPERTIES LABELS "regression")

# Pending acceptance tests. They exit 77 => reported as "Skipped" (visible in
# ctest output), never as a silent pass. Replace each with the real test when
# its dependency lands (see README "Pending gates").
function(sched_pending name label reason)
  add_test(NAME ${name} COMMAND sh -c "echo 'PENDING: ${reason}'; exit 77")
  set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77 LABELS "${label}")
endfunction()

sched_pending(determinism determinism "same seed bit-identical across -O0/-O2 with sigma>0 (needs eps noise table, D4); repeat-run checks already in regression_heft80")
sched_pending(bounds_check bounds "makespan >= max(critical path, work/rate) (needs engine main loop)")
