# Zig as the C and C++ compiler for the host's own system, for the tools the build runs on the
# host (talcite's generator of texts). Whoever includes this file sets TWA_ZIG, the zig program.
# No system name is set, so CMake does not take this for a cross build. Archives are made by
# `zig ar`, because CMake does not accept a list in CMAKE_AR.
set(CMAKE_C_COMPILER "${TWA_ZIG}" cc)
set(CMAKE_CXX_COMPILER "${TWA_ZIG}" c++)

foreach(twa_language C CXX)
  set(CMAKE_${twa_language}_ARCHIVE_CREATE "\"${TWA_ZIG}\" ar qc <TARGET> <OBJECTS>")
  set(CMAKE_${twa_language}_ARCHIVE_APPEND "\"${TWA_ZIG}\" ar q <TARGET> <OBJECTS>")
  set(CMAKE_${twa_language}_ARCHIVE_FINISH "\"${TWA_ZIG}\" ranlib <TARGET>")
endforeach()
