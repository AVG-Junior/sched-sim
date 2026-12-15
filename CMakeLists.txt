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
option(SCHED_STATS "Enable deterministic op counters (SCHED_STATS=1)" OFF)
option(SCHED_SANITIZE "Build with AddressSanitizer + UBSan" OFF)

# Shared warning / sanitizer flags, applied to every target via sched_flags.
add_library(sched_flags INTERFACE)
target_compile_options(sched_flags INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wfloat-equal)
if(SCHED_WERROR)
  target_compile_options(sched_flags INTERFACE -Werror)
endif()
if(SCHED_CHECKS)
  target_compile_definitions(sched_flags INTERFACE SCHED_CHECKS=1)
endif()
if(SCHED_STATS)
  target_compile_definitions(sched_flags INTERFACE SCHED_STATS=1)
endif()
if(SCHED_SANITIZE)
  target_compile_options(sched_flags INTERFACE
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(sched_flags INTERFACE -fsanitize=address,undefined)
endif()

add_library(dag src/dag.c src/dag_algo.c src/dag_csr.c src/dag_io.c src/dag_gen.c)
target_include_directories(dag PUBLIC include)
target_link_libraries(dag PRIVATE sched_flags)
if(UNIX)
  target_link_libraries(dag PUBLIC m)
endif()

add_executable(dag_cli src/dag_cli.c)
target_link_libraries(dag_cli PRIVATE dag sched_flags)

add_library(schedsim src/engine.c src/heap.c src/policy_rr.c)
target_include_directories(schedsim PUBLIC include)
target_include_directories(schedsim PRIVATE src)
target_compile_definitions(schedsim PRIVATE _POSIX_C_SOURCE=200809L) # clock_gettime under strict -std=c11
target_link_libraries(schedsim PRIVATE sched_flags)

# Placeholder for module B; swap for B's real library when it lands.
add_library(sched_b_stub STATIC stubs/b_stub.c)
target_link_libraries(sched_b_stub PUBLIC schedsim PRIVATE sched_flags)

enable_testing()
add_subdirectory(tests)
