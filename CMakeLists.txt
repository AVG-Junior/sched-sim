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

add_library(schedsim src/engine.c)
target_include_directories(schedsim PUBLIC include)
target_link_libraries(schedsim PRIVATE sched_flags)

enable_testing()
add_subdirectory(tests)
