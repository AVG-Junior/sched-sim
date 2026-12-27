add_executable(sched_paper_worker worker.c paper_workload.c)
target_include_directories(sched_paper_worker PRIVATE "${PROJECT_SOURCE_DIR}/tests")
target_include_directories(sched_paper_worker PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(sched_paper_worker PRIVATE _POSIX_C_SOURCE=200809L)
target_link_libraries(sched_paper_worker PRIVATE heft_fixture schedsim sched_flags)

# A's DAG reader can be supplied from its checkout before it is merged into develop.
set(SCHED_DAG_SOURCE_DIR "" CACHE PATH "Module A checkout with src/dag_io.c")
if(SCHED_DAG_SOURCE_DIR AND NOT TARGET dag)
  add_library(experiment_dag STATIC
    "${SCHED_DAG_SOURCE_DIR}/src/dag.c" "${SCHED_DAG_SOURCE_DIR}/src/dag_io.c"
    "${SCHED_DAG_SOURCE_DIR}/src/dag_algo.c" "${SCHED_DAG_SOURCE_DIR}/src/dag_csr.c")
  target_include_directories(experiment_dag PUBLIC "${SCHED_DAG_SOURCE_DIR}/include")
  target_link_libraries(experiment_dag PUBLIC m)
  set(dag_reader experiment_dag)
elseif(TARGET dag)
  set(dag_reader dag)
endif()
if(dag_reader)
  add_executable(sched_file_worker worker.c file_workload.c)
  target_include_directories(sched_file_worker PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_compile_definitions(sched_file_worker PRIVATE _POSIX_C_SOURCE=200809L)
  target_link_libraries(sched_file_worker PRIVATE schedsim ${dag_reader} sched_flags)
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME experiment_batch
    COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/tests/test_batch.py" "${PROJECT_BINARY_DIR}")
  set_tests_properties(experiment_batch PROPERTIES LABELS "regression")
endif()
