cmake_minimum_required(VERSION 3.25)
project(lob LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(LOB_WERROR "Treat warnings as errors" OFF)
set(LOB_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. 'address,undefined' or 'thread'")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# global on purpose so gtest gets built with the sanitizer too
if(LOB_SANITIZE)
  add_compile_options(-fsanitize=${LOB_SANITIZE} -fno-sanitize-recover=all
                      -fno-omit-frame-pointer -O1)
  add_link_options(-fsanitize=${LOB_SANITIZE})
endif()

# header only, the books are templates
add_library(lob INTERFACE)
target_include_directories(lob INTERFACE include)
target_compile_options(lob INTERFACE
  -Wall -Wextra -Wpedantic -Wconversion -Wshadow
  $<$<BOOL:${LOB_WERROR}>:-Werror>)

add_executable(lob_bench bench/bench_main.cpp)
target_link_libraries(lob_bench PRIVATE lob)

add_executable(lob_demo examples/demo.cpp)
target_link_libraries(lob_demo PRIVATE lob)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
