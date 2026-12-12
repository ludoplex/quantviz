# quantviz.com: one Cosmopolitan APE (x86-64 + aarch64) around quantviz::view.
#
# cmake -S standalone -B build/standalone -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/cosmocc.cmake
cmake_minimum_required(VERSION 3.14...3.22)

project(quantvizStandalone LANGUAGES C)

if(NOT CMAKE_C_COMPILER MATCHES "cosmocc")
  message(
    FATAL_ERROR
      "The standalone program is built with cosmocc: pass -DCMAKE_TOOLCHAIN_FILE=<repository>/cmake/cosmocc.cmake"
  )
endif()

set(ROOT ${CMAKE_CURRENT_LIST_DIR}/..)
set(CS ${ROOT}/third_party/cosmo-sokol)

add_subdirectory(${ROOT} ${CMAKE_CURRENT_BINARY_DIR}/quantviz)

add_executable(
  ${PROJECT_NAME}
  source/main.c
  source/cli.c
  source/win_exceptions.c
  # cosmo-sokol: every OS backend is compiled in; sokol_cosmo.c picks one at run time
  ${CS}/shims/sokol/sokol_linux.c
  ${CS}/shims/linux/gl.c
  ${CS}/shims/linux/x11.c
  ${CS}/shims/cosmo/dlopen.c
  ${CS}/shims/sokol/sokol_windows.c
  ${CS}/nvapi/nvapi.c
  ${CS}/win32_tweaks.c
  ${CS}/shims/sokol/sokol_macos.c
  ${CS}/shims/macos/objc_runtime.c
  ${CS}/shims/sokol/sokol_shared.c
  ${CS}/shims/sokol/sokol_cosmo.c
)
set_target_properties(
  ${PROJECT_NAME} PROPERTIES OUTPUT_NAME quantviz.com C_STANDARD 11 C_EXTENSIONS ON
)
target_include_directories(${PROJECT_NAME} PRIVATE ${CS}/deps/sokol ${CS} source)
target_compile_options(
  ${PROJECT_NAME} PRIVATE -mcosmo -Wall -Wno-unused-function -Wno-missing-braces
)
# see source/win_exceptions.c
target_link_options(
  ${PROJECT_NAME} PRIVATE -mcosmo -Wl,--wrap=__imp_AddVectoredExceptionHandler
  -Wl,--wrap=AddVectoredExceptionHandler
)
target_link_libraries(${PROJECT_NAME} PRIVATE quantviz::view)

# Patched cosmo_dlopen(), see the note in shims/cosmo. C23 is what Cosmopolitan builds itself with.
# cosmocc takes no assembly, so assemble once per processor; at link time cosmocc looks for the
# AArch64 object in .aarch64/ next to the x86-64 one.
set_source_files_properties(${CS}/shims/cosmo/dlopen.c PROPERTIES COMPILE_OPTIONS "-std=gnu23")
set(TRAMP ${CS}/shims/cosmo/foreign_tramp.S)
set(AFLAGS -D_COSMO_SOURCE -include libc/integral/normalize.inc -c)
add_custom_command(
  OUTPUT foreign_tramp.o
  COMMAND ${CMAKE_COMMAND} -E make_directory .aarch64
  COMMAND ${COSMOCC}/bin/aarch64-unknown-cosmo-cc ${AFLAGS} -o .aarch64/foreign_tramp.o ${TRAMP}
  COMMAND ${COSMOCC}/bin/x86_64-unknown-cosmo-cc ${AFLAGS} -o foreign_tramp.o ${TRAMP}
  DEPENDS ${TRAMP}
  VERBATIM
)
target_sources(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/foreign_tramp.o)

# per-backend header shims (each backend sees only its own OS headers)
set_source_files_properties(
  ${CS}/shims/sokol/sokol_linux.c ${CS}/shims/linux/gl.c ${CS}/shims/linux/x11.c
  PROPERTIES COMPILE_OPTIONS "-I${CS}/shims/linux"
)
# C23 here because cosmocc 5.0.0 defines struct NtSidIdentifierAuthority twice
# (libc/nt/struct/sid.h)
set_source_files_properties(
  ${CS}/shims/sokol/sokol_windows.c ${CS}/nvapi/nvapi.c ${CS}/win32_tweaks.c
  PROPERTIES COMPILE_OPTIONS "-std=gnu23;-I${CS}/shims/win32;-I${COSMOCC}/include/libc/nt"
)
set_source_files_properties(
  ${CS}/shims/sokol/sokol_macos.c ${CS}/shims/macos/objc_runtime.c PROPERTIES COMPILE_OPTIONS
                                                                              "-I${CS}/shims/macos"
)

add_executable(pe_stack source/pe_stack.c)
add_dependencies(${PROJECT_NAME} pe_stack)

# licences and README go into the APE's PKZIP section, readable at /zip/. The payload is appended
# after linking, so relink when the README changes.
set(ZIPDIR ${CMAKE_CURRENT_BINARY_DIR}/zipdir)
set(PAYLOAD ${CMAKE_CURRENT_BINARY_DIR}/payload.zip)
set(E ${CMAKE_COMMAND} -E)
set_target_properties(${PROJECT_NAME} PROPERTIES LINK_DEPENDS "${ROOT}/README.md")
add_custom_command(
  TARGET ${PROJECT_NAME}
  POST_BUILD
  COMMAND ${E} rm -rf ${ZIPDIR} ${PAYLOAD}
  COMMAND ${E} make_directory ${ZIPDIR}/licenses
  COMMAND ${E} copy ${ROOT}/README.md ${ZIPDIR}/README.md
  COMMAND ${E} copy ${CS}/LICENSE ${ZIPDIR}/licenses/cosmo-sokol.txt
  COMMAND ${E} copy ${CS}/deps/sokol/LICENSE ${ZIPDIR}/licenses/sokol.txt
  COMMAND ${E} copy ${ROOT}/third_party/ggml-tables/LICENSE ${ZIPDIR}/licenses/ggml-tables.txt
  COMMAND ${E} chdir ${ZIPDIR} ${E} tar cf ${PAYLOAD} --format=zip .
  COMMAND ${COSMO_ZIPCOPY} ${PAYLOAD} $<TARGET_FILE:${PROJECT_NAME}>
  COMMAND pe_stack $<TARGET_FILE:${PROJECT_NAME}> 0x100000
  VERBATIM
)
