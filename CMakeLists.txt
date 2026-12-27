cmake_minimum_required(VERSION 3.20)
project(schedsim VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(SCHED_WERROR "Treat warnings as errors" ON)
option(SCHED_CHECKS "Enable engine invariant asserts (SCHED_CHECKS=1)" OFF)
option(SCHED_SANITIZE "Build with AddressSanitizer + UBSan" OFF)

# Shared warning / sanitizer flags, applied to every target via sched_flags.
add_library(sched_flags INTERFACE)
target_compile_options(sched_flags INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wfloat-equal
  # An interface function defined without its header compiles even with a wrong
  # signature; these two turn that into an error.
  -Wmissing-prototypes -Wstrict-prototypes
  -Wformat=2 -Wvla
  "$<$<C_COMPILER_ID:GNU>:-Wduplicated-cond;-Wlogical-op;-Wdouble-promotion>"
  # No fused multiply-add: clang would round differently from gcc where the CPU has it.
  -ffp-contract=off)
if(SCHED_WERROR)
  target_compile_options(sched_flags INTERFACE -Werror)
endif()
if(SCHED_CHECKS)
  target_compile_definitions(sched_flags INTERFACE SCHED_CHECKS=1)
endif()
if(SCHED_SANITIZE)
  # The two float checks are not part of `undefined`.
  set(SCHED_SAN -fsanitize=address,undefined,float-cast-overflow,float-divide-by-zero)
  target_compile_options(sched_flags INTERFACE
    ${SCHED_SAN} -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(sched_flags INTERFACE ${SCHED_SAN})
endif()

add_library(dag src/dag.c src/dag_algo.c src/dag_csr.c src/dag_io.c src/dag_gen.c)
target_include_directories(dag PUBLIC include)
target_link_libraries(dag PRIVATE sched_flags)
if(UNIX)
  target_link_libraries(dag PUBLIC m)
endif()

add_executable(dag_cli src/dag_cli.c)
target_link_libraries(dag_cli PRIVATE dag sched_flags)

set(SCHED_ENGINE_SOURCES
  src/engine.c src/heap.c src/noise.c src/trace.c src/csv_out.c src/cost.c
  src/policy_rr.c src/policy_eft.c src/policy_eft_wait.c src/policy_table.c
  src/policy_weighted.c src/policy_peft.c)
add_library(schedsim ${SCHED_ENGINE_SOURCES} src/static_schedule.c)
list(TRANSFORM SCHED_ENGINE_SOURCES PREPEND ${PROJECT_SOURCE_DIR}/ OUTPUT_VARIABLE SCHED_ENGINE_SOURCES_ABS)
target_include_directories(schedsim PUBLIC include)
target_include_directories(schedsim PRIVATE src)
target_compile_definitions(schedsim PRIVATE _POSIX_C_SOURCE=200809L) # clock_gettime under strict -std=c11
target_link_libraries(schedsim PRIVATE sched_flags PUBLIC m) # m: exp/log in src/noise.c

# Module B: est_time, comm_time, energy, idle energy, bias tables.
add_library(sched_b STATIC src/model.c)
target_include_directories(sched_b PRIVATE src)
target_link_libraries(sched_b PUBLIC schedsim PRIVATE sched_flags)

# Constant times, for programs without a workload.
add_library(sched_b_stub STATIC stubs/b_stub.c)
target_link_libraries(sched_b_stub PUBLIC schedsim PRIVATE sched_flags)

enable_testing()
add_subdirectory(tests)
add_subdirectory(experiments)
