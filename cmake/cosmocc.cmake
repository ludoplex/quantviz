# Toolchain file: build Actually Portable Executables with cosmocc. cmake -S standalone -B build
# -DCMAKE_TOOLCHAIN_FILE=cmake/cosmocc.cmake COSMOCC (env or cache) points at an unpacked cosmocc
# release.
if(NOT COSMOCC)
  if(DEFINED ENV{COSMOCC})
    set(COSMOCC "$ENV{COSMOCC}")
  else()
    set(COSMOCC "$ENV{HOME}/.local/opt/cosmocc-5.0.0")
  endif()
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
