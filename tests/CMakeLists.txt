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

add_executable(test_dag test_dag.c)
target_link_libraries(test_dag PRIVATE dag sched_flags)
target_compile_definitions(test_dag PRIVATE DAG_DATA_DIR="${PROJECT_SOURCE_DIR}/data")
add_test(NAME dag_module COMMAND test_dag)
set_tests_properties(dag_module PROPERTIES LABELS "unit")

add_executable(test_dag_sched_bridge test_dag_sched_bridge.c)
target_link_libraries(test_dag_sched_bridge PRIVATE dag schedsim sched_flags)
target_compile_definitions(test_dag_sched_bridge PRIVATE DAG_DATA_DIR="${PROJECT_SOURCE_DIR}/data")
add_test(NAME dag_sched_bridge COMMAND test_dag_sched_bridge)
set_tests_properties(dag_sched_bridge PROPERTIES LABELS "integration")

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
