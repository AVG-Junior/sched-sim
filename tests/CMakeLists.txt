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
target_compile_definitions(test_engine_rr PRIVATE _POSIX_C_SOURCE=200809L) # clock_gettime
add_test(NAME engine_rr COMMAND test_engine_rr)
set_tests_properties(engine_rr PROPERTIES LABELS "unit")

add_executable(test_noise test_noise.c)
target_include_directories(test_noise PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_noise PRIVATE schedsim sched_flags)
add_test(NAME noise COMMAND test_noise)
set_tests_properties(noise PROPERTIES LABELS "unit")

add_executable(test_model test_model.c)
target_link_libraries(test_model PRIVATE sched_b schedsim sched_flags)
add_test(NAME model COMMAND test_model)
set_tests_properties(model PROPERTIES LABELS "unit")

add_executable(test_dag test_dag.c)
target_link_libraries(test_dag PRIVATE dag sched_flags)
target_compile_definitions(test_dag PRIVATE DAG_DATA_DIR="${PROJECT_SOURCE_DIR}/data")
add_test(NAME dag_module COMMAND test_dag)
set_tests_properties(dag_module PROPERTIES LABELS "unit")
add_test(NAME dag_cli_exit_code
  COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:dag_cli> -DDATA=${PROJECT_SOURCE_DIR}/data
          -DOUT=${CMAKE_CURRENT_BINARY_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/dag_cli_exit.cmake)
set_tests_properties(dag_cli_exit_code PROPERTIES LABELS "unit")

add_executable(test_dag_sched_bridge test_dag_sched_bridge.c)
target_link_libraries(test_dag_sched_bridge PRIVATE dag schedsim sched_flags)
target_compile_definitions(test_dag_sched_bridge PRIVATE DAG_DATA_DIR="${PROJECT_SOURCE_DIR}/data")
add_test(NAME dag_sched_bridge COMMAND test_dag_sched_bridge)
set_tests_properties(dag_sched_bridge PROPERTIES LABELS "integration")

add_library(heft_fixture STATIC heft_fixture.c)
target_link_libraries(heft_fixture PUBLIC schedsim PRIVATE sched_flags)

add_executable(test_heft_example test_heft_example.c)
target_include_directories(test_heft_example PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_heft_example PRIVATE heft_fixture schedsim sched_flags)
target_compile_definitions(test_heft_example PRIVATE SCHED_EXPECTED_DIR="${CMAKE_CURRENT_SOURCE_DIR}/expected")
add_test(NAME regression_heft80 COMMAND test_heft_example)
set_tests_properties(regression_heft80 PROPERTIES LABELS "regression")

add_executable(test_trace test_trace.c)
target_link_libraries(test_trace PRIVATE schedsim sched_flags)
add_test(NAME trace COMMAND test_trace)
set_tests_properties(trace PROPERTIES LABELS "unit")

add_executable(test_weighted test_weighted.c)
target_include_directories(test_weighted PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(test_weighted PRIVATE schedsim sched_flags)
add_test(NAME weighted COMMAND test_weighted)
set_tests_properties(weighted PROPERTIES LABELS "unit")

# --wrap replaces the allocation calls made by our own objects, not those in libc.
add_executable(test_alloc test_alloc.c)
target_link_libraries(test_alloc PRIVATE schedsim sched_flags)
target_link_options(test_alloc PRIVATE
  "LINKER:--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free")
add_test(NAME alloc COMMAND test_alloc)
set_tests_properties(alloc PROPERTIES LABELS "unit")

add_executable(test_csv test_csv.c)
target_link_libraries(test_csv PRIVATE heft_fixture schedsim sched_flags)
target_compile_definitions(test_csv PRIVATE SCHED_EXPECTED_DIR="${CMAKE_CURRENT_SOURCE_DIR}/expected")
add_test(NAME regression_csv COMMAND test_csv)
set_tests_properties(regression_csv PROPERTIES LABELS "regression")

# Properties of any schedule, on random graphs; replaces the former bounds_check.
add_executable(prop_sched prop_sched.c validate.c)
target_include_directories(prop_sched PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(prop_sched PRIVATE schedsim sched_flags)
add_test(NAME properties COMMAND prop_sched)
add_test(NAME properties_large COMMAND prop_sched large 10000)
add_test(NAME properties_tolerance COMMAND prop_sched tolerance)
set_tests_properties(properties properties_large properties_tolerance PROPERTIES LABELS "simulation")

# Determinism: the same engine sources built at -O0 and at -O2 must print
# bit-identical logs and results (times in %a via SCHED_LOG_HEX). The target's
# -O flag comes after the build type's, so it wins.
foreach(opt O0 O2)
  add_library(schedsim_det_${opt} STATIC ${SCHED_ENGINE_SOURCES_ABS}
              ${PROJECT_SOURCE_DIR}/src/static_schedule.c) # OCT and HEFT plan
  target_include_directories(schedsim_det_${opt} PUBLIC ${PROJECT_SOURCE_DIR}/include
                             PRIVATE ${PROJECT_SOURCE_DIR}/src)
  target_compile_definitions(schedsim_det_${opt} PRIVATE _POSIX_C_SOURCE=200809L SCHED_LOG_HEX=1)
  target_compile_options(schedsim_det_${opt} PRIVATE -${opt})
  target_link_libraries(schedsim_det_${opt} PRIVATE sched_flags PUBLIC m)
  add_executable(det_dump_${opt} det_dump.c heft_fixture.c)
  target_compile_options(det_dump_${opt} PRIVATE -${opt})
  target_link_libraries(det_dump_${opt} PRIVATE schedsim_det_${opt} sched_flags)
endforeach()
add_test(NAME determinism
  COMMAND ${CMAKE_COMMAND} -DA=$<TARGET_FILE:det_dump_O0> -DB=$<TARGET_FILE:det_dump_O2>
          -DOUT=${CMAKE_CURRENT_BINARY_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/det_compare.cmake)
set_tests_properties(determinism PROPERTIES LABELS "determinism")
