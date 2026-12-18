cmake_minimum_required(VERSION 3.16)
project(lob_matching_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(lob_core INTERFACE)
target_include_directories(lob_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

if (MSVC)
  target_compile_options(lob_core INTERFACE /W4 /O2)
else()
  target_compile_options(lob_core INTERFACE -Wall -Wextra -Wpedantic -O3)
endif()

add_executable(lob_benchmark src/benchmark.cpp)
target_link_libraries(lob_benchmark PRIVATE lob_core)

add_executable(lob_tests tests/test_order_book.cpp)
target_link_libraries(lob_tests PRIVATE lob_core)

enable_testing()
add_test(NAME OrderBookUnitTests COMMAND lob_tests)
