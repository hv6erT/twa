# Linux and FreeBSD with Zig used as the C and C++ compiler (clang with a libc++ built for the
# given target). Whoever includes this file sets:
#   TWA_ZIG: the zig program,
#   TWA_ZIG_TARGET: the Zig target, e.g. x86_64-linux-gnu.2.31 or aarch64-freebsd.14.0,
#   TWA_SYSTEM_NAME: Linux or FreeBSD,
#   TWA_SYSTEM_PROCESSOR: x86_64 or aarch64.
#
# The glibc version in the target name is the oldest one Zig links against, so the binary runs on
# every system with a newer one. libc++ is linked statically, so the system's libstdc++ plays no
# part.
#
# CMake accepts a compiler with arguments (a list: the program and its fixed arguments). Archives
# are made by `zig ar`, because CMake does not accept a list in CMAKE_AR.
set(CMAKE_SYSTEM_NAME ${TWA_SYSTEM_NAME})
set(CMAKE_SYSTEM_PROCESSOR ${TWA_SYSTEM_PROCESSOR})

set(CMAKE_C_COMPILER "${TWA_ZIG}" cc -target ${TWA_ZIG_TARGET})
set(CMAKE_CXX_COMPILER "${TWA_ZIG}" c++ -target ${TWA_ZIG_TARGET})

foreach(twa_language C CXX)
  set(CMAKE_${twa_language}_ARCHIVE_CREATE "\"${TWA_ZIG}\" ar qc <TARGET> <OBJECTS>")
  set(CMAKE_${twa_language}_ARCHIVE_APPEND "\"${TWA_ZIG}\" ar q <TARGET> <OBJECTS>")
  set(CMAKE_${twa_language}_ARCHIVE_FINISH "\"${TWA_ZIG}\" ranlib <TARGET>")
endforeach()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(CMAKE_EXE_LINKER_FLAGS_RELEASE_INIT "-s")
