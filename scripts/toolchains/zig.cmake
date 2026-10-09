# Linux i FreeBSD z Ziga użytego jako kompilator C i C++ (clang z libc++ zbudowaną pod wskazany cel).
# Ustawia ten, kto włącza plik:
#   TWA_ZIG — program zig,
#   TWA_ZIG_TARGET — cel Ziga, np. x86_64-linux-gnu.2.31 albo aarch64-freebsd.14.0,
#   TWA_SYSTEM_NAME — Linux albo FreeBSD,
#   TWA_SYSTEM_PROCESSOR — x86_64 albo aarch64.
#
# Glibc w nazwie celu to najstarsza wersja, przeciw której Zig linkuje — binarka idzie na każdym
# systemie z nowszą. libc++ wchodzi statycznie, więc libstdc++ systemu nie gra roli.
#
# CMake przyjmuje kompilator z argumentami (lista: program i stałe argumenty). Archiwa składa
# `zig ar`, bo CMake nie przyjmuje listy w CMAKE_AR.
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
