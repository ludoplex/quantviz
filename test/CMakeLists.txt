cmake_minimum_required(VERSION 3.14...3.22)

project(quantvizTests LANGUAGES C CXX)

# ---- Options ----

option(ENABLE_TEST_COVERAGE "Enable test coverage" OFF)
option(TEST_INSTALLED_VERSION "Test the version found by find_package" OFF)

# --- Import tools ----

include(../cmake/tools.cmake)

# ---- Dependencies ----

include(../cmake/CPM.cmake)

CPMAddPackage("gh:doctest/doctest@2.5.2")
CPMAddPackage("gh:TheLartians/Format.cmake@1.8.3")

if(TEST_INSTALLED_VERSION)
  find_package(quantviz REQUIRED)
else()
  CPMAddPackage(NAME quantviz SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/..)
endif()

# ---- Create binary ----

set(sources source/main.cpp source/format_test.cpp source/open_test.cpp)
if(TARGET quantviz::view) # not part of the installed package
  list(APPEND sources source/view_test.cpp)
endif()
add_executable(${PROJECT_NAME} ${sources})
target_link_libraries(${PROJECT_NAME} doctest::doctest quantviz::quantviz)
if(TARGET quantviz::view)
  target_link_libraries(${PROJECT_NAME} quantviz::view)
endif()
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_STANDARD 17)
if(COSMOCC) # doctest's own declarations do not match cosmocc's C++ library
  target_compile_definitions(${PROJECT_NAME} PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
endif()

# enable compiler warnings
if(NOT TEST_INSTALLED_VERSION)
  if(CMAKE_C_COMPILER_ID MATCHES "Clang" OR CMAKE_C_COMPILER_ID MATCHES "GNU")
    foreach(target quantviz quantviz_view)
      target_compile_options(${target} PRIVATE -Wall -Wpedantic -Wextra -Werror)
    endforeach()
  endif()
endif()

# ---- Add quantvizTests ----

enable_testing()

# Note: doctest and similar testing frameworks can automatically configure CMake tests. For other
# testing frameworks add the tests target instead: add_test(NAME ${PROJECT_NAME} COMMAND
# ${PROJECT_NAME})

include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
doctest_discover_tests(${PROJECT_NAME})

# ---- code coverage ----

if(ENABLE_TEST_COVERAGE)
  target_compile_options(quantviz PUBLIC -O0 -g -fprofile-arcs -ftest-coverage)
  target_link_options(quantviz PUBLIC -fprofile-arcs -ftest-coverage)
endif()
