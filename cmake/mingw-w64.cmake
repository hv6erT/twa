# Building twa for 64-bit Windows from Linux with MinGW-w64 of GCC 14 or newer (tal refuses GCC 13,
# the one of the packages g++-mingw-w64-x86-64 of Ubuntu 24.04): the compilers of that prefix, the
# program linked whole, so that it needs no DLL of GCC beside it.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(twa_mingw x86_64-w64-mingw32)
set(CMAKE_C_COMPILER ${twa_mingw}-gcc)
set(CMAKE_CXX_COMPILER ${twa_mingw}-g++)
set(CMAKE_RC_COMPILER ${twa_mingw}-windres)

set(CMAKE_FIND_ROOT_PATH /usr/${twa_mingw})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -static-libgcc -static-libstdc++")
