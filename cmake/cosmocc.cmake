# Toolchain file: build Actually Portable Executables with cosmocc. cmake -S standalone -B build
# -DCMAKE_TOOLCHAIN_FILE=cmake/cosmocc.cmake COSMOCC (env or cache) points at an unpacked cosmocc
# release; without it the pinned one in .cosmocc/ is fetched by scripts/download-cosmocc.sh.
get_filename_component(COSMOCC_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
file(STRINGS "${COSMOCC_ROOT}/cosmocc.mk" COSMOCC_PIN REGEX "^[A-Z0-9_]+=")
foreach(line IN LISTS COSMOCC_PIN)
  string(REGEX MATCH "^([A-Z0-9_]+)=(.*)$" _ "${line}")
  set(${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()
if(NOT COSMOCC)
  if(DEFINED ENV{COSMOCC})
    set(COSMOCC "$ENV{COSMOCC}")
  else()
    set(COSMOCC "${COSMOCC_ROOT}/.cosmocc/${COSMOCC_VERSION}")
    if(NOT EXISTS "${COSMOCC}/bin/cosmocc")
      execute_process(
        COMMAND sh scripts/download-cosmocc.sh .cosmocc/${COSMOCC_VERSION} ${COSMOCC_VERSION}
                ${COSMOCC_SHA256}
        WORKING_DIRECTORY "${COSMOCC_ROOT}"
        RESULT_VARIABLE COSMOCC_FETCH
      )
      if(NOT COSMOCC_FETCH EQUAL 0)
        message(FATAL_ERROR "scripts/download-cosmocc.sh failed for cosmocc ${COSMOCC_VERSION}")
      endif()
    endif()
  endif()
endif()
execute_process(
  COMMAND "${COSMOCC}/bin/cosmocc" --version
  OUTPUT_VARIABLE COSMOCC_VERSION_TEXT
  ERROR_QUIET
)
string(FIND "${COSMOCC_VERSION_TEXT}" "(GCC) ${COSMOCC_GCC}" COSMOCC_GCC_AT)
if(COSMOCC_GCC_AT EQUAL -1)
  message(
    FATAL_ERROR
      "${COSMOCC}/bin/cosmocc is not cosmocc ${COSMOCC_VERSION}; unset COSMOCC to use scripts/download-cosmocc.sh"
  )
endif()
set(COSMOCC
    "${COSMOCC}"
    CACHE PATH "cosmocc toolchain root"
)
set(CMAKE_C_COMPILER "${COSMOCC}/bin/cosmocc")
set(CMAKE_CXX_COMPILER "${COSMOCC}/bin/cosmoc++")
set(CMAKE_AR
    "${COSMOCC}/bin/cosmoar"
    CACHE FILEPATH "" FORCE
)
# cosmoar indexes both halves of a fat archive (x86-64 + .aarch64/) itself via the `s` modifier;
# cosmoranlib would only index the x86-64 half (and ships without its execute bit), so archives are
# created indexed in one step
foreach(lang C CXX)
  set(CMAKE_${lang}_ARCHIVE_CREATE "<CMAKE_AR> rcsD <TARGET> <LINK_FLAGS> <OBJECTS>")
  set(CMAKE_${lang}_ARCHIVE_APPEND "<CMAKE_AR> rsD <TARGET> <LINK_FLAGS> <OBJECTS>")
  set(CMAKE_${lang}_ARCHIVE_FINISH "")
endforeach()
set(COSMO_ZIPCOPY "${COSMOCC}/bin/zipcopy")
