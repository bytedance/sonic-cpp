cmake_minimum_required(VERSION 3.11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
project(
  sonic_cpp
  VERSION 1.0.0
  DESCRIPTION "A fast JSON serializing & deserializing library, accelerated by SIMD."
  LANGUAGES CXX)

option(BUILD_UNITTEST "Build unittest." ON)
option(BUILD_FUZZ "Build fuzz." OFF)
option(BUILD_BENCH "Build benchmark." OFF)
option(ENABLE_SVE2_128 "Build for Arm SVE2 with 128 bit vector size" OFF)
option(ENABLE_SVE2_256 "Build for Arm SVE2 with 256 bit vector size" OFF)
option(ENABLE_RISCV_ZBB "Enable RISC-V Zbb extension for bit manipulation optimizations" OFF)

if(ENABLE_SVE2_128 AND ENABLE_SVE2_256)
  message(FATAL_ERROR "ENABLE_SVE2_128 and ENABLE_SVE2_256 are mutually exclusive")
endif()

set(CMAKE_CXX_EXTENSIONS OFF)
if(BUILD_UNITTEST)
  add_subdirectory(tests)
endif()


if(BUILD_FUZZ)
  add_subdirectory(fuzz)
endif()

if(BUILD_BENCH)
  add_subdirectory(benchmark)
endif()
