cmake_minimum_required(VERSION 3.14...3.22)

# ---- Project ----

project(
  quantviz
  VERSION 0.1.0
  LANGUAGES C
)

# ---- Include guards ----

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
  message(
    FATAL_ERROR
      "In-source builds not allowed. Please make a new directory (called a build directory) and run CMake from there."
  )
endif()

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
  set(QUANTVIZ_TOP_LEVEL ON)
else()
  set(QUANTVIZ_TOP_LEVEL OFF)
endif()

option(QUANTVIZ_VIEW "Build quantviz::view, the Nuklear user interface" ON)
option(QUANTVIZ_INSTALL "Create install rules for quantviz::quantviz" ${QUANTVIZ_TOP_LEVEL})
# a host that already has Nuklear points this at its own copy, so both compile the same header
set(QUANTVIZ_NUKLEAR_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cosmo-sokol/deps/nuklear"
    CACHE PATH "Directory that holds nuklear.h"
)

# ---- quantviz::quantviz: files, formats, statistics ----

add_library(
  quantviz STATIC
  source/gguf.c
  source/zip.c
  source/open.c
  source/qformat.c
  source/stats.c
  source/report.c
  source/selftest.c
)
add_library(quantviz::quantviz ALIAS quantviz)
# pread, strdup and strcasecmp are POSIX, so ask for GNU C
set_target_properties(
  quantviz PROPERTIES C_STANDARD 11 C_EXTENSIONS ON POSITION_INDEPENDENT_CODE ON
)
target_include_directories(
  quantviz
  PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
         $<INSTALL_INTERFACE:include/${PROJECT_NAME}-${PROJECT_VERSION}>
  PRIVATE third_party/ggml-tables
)
target_link_libraries(quantviz PUBLIC m)

# ---- quantviz::view: the user interface, drawn into the host's nk_context ----

if(QUANTVIZ_VIEW)
  add_library(quantviz_view STATIC source/view.c)
  add_library(quantviz::view ALIAS quantviz_view)
  set_target_properties(
    quantviz_view PROPERTIES C_STANDARD 11 C_EXTENSIONS ON POSITION_INDEPENDENT_CODE ON
  )
  target_link_libraries(quantviz_view PUBLIC quantviz)
  target_include_directories(quantviz_view SYSTEM PUBLIC ${QUANTVIZ_NUKLEAR_DIR})
  # these change Nuklear's struct layouts: PUBLIC so that the host compiles with the same set
  target_compile_definitions(
    quantviz_view
    PUBLIC NK_INCLUDE_FIXED_TYPES
           NK_INCLUDE_STANDARD_IO
           NK_INCLUDE_STANDARD_VARARGS
           NK_INCLUDE_DEFAULT_ALLOCATOR
           NK_INCLUDE_VERTEX_BUFFER_OUTPUT
           NK_INCLUDE_FONT_BAKING
           NK_INCLUDE_DEFAULT_FONT
  )
endif()

# ---- Create an installable target ----
# this allows users to install and find the library via `find_package()`.

if(QUANTVIZ_INSTALL)
  include(cmake/CPM.cmake)
  CPMAddPackage("gh:TheLartians/PackageProject.cmake@1.13.0")
  packageProject(
    NAME ${PROJECT_NAME}
    VERSION ${PROJECT_VERSION}
    NAMESPACE ${PROJECT_NAME}
    BINARY_DIR ${PROJECT_BINARY_DIR}
    INCLUDE_DIR ${PROJECT_SOURCE_DIR}/include
    INCLUDE_DESTINATION include/${PROJECT_NAME}-${PROJECT_VERSION}
    VERSION_HEADER "quantviz/version.h"
    COMPATIBILITY SameMajorVersion
  )
endif()
