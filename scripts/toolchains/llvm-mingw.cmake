# Windows with llvm-mingw (clang, lld, libc++, mingw-w64). Whoever includes this file (the
# toolchain file written by scripts/build.cmake, or one's own) sets:
#   TWA_LLVM_MINGW: the llvm-mingw directory (with bin/ inside),
#   TWA_WINDOWS_ARCH: x86_64 or aarch64.
#
# The mingw-w64 headers hide newer declarations behind _WIN32_WINNT, and llvm-mingw defaults to
# 0x601 (Windows 7). The code uses Windows 10 constants (CNG with curve 25519, the certificate
# chain) and checks by itself whether the system has them, so both variants get the Windows 10
# headers.
# What an older system lacks is guarded by the check of imports, not by the headers.
#
# Everything is linked statically (`-static`): libc++, libunwind and winpthreads go into the
# program, and no DLL from outside the system lies next to it.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR ${TWA_WINDOWS_ARCH})

set(twa_triple ${TWA_WINDOWS_ARCH}-w64-mingw32)

if(CMAKE_HOST_WIN32)
  set(twa_suffix ".exe")
else()
  set(twa_suffix "")
endif()

set(CMAKE_C_COMPILER "${TWA_LLVM_MINGW}/bin/${twa_triple}-clang${twa_suffix}")
set(CMAKE_CXX_COMPILER "${TWA_LLVM_MINGW}/bin/${twa_triple}-clang++${twa_suffix}")
set(CMAKE_RC_COMPILER "${TWA_LLVM_MINGW}/bin/${twa_triple}-windres${twa_suffix}")
set(CMAKE_AR "${TWA_LLVM_MINGW}/bin/llvm-ar${twa_suffix}")
set(CMAKE_RANLIB "${TWA_LLVM_MINGW}/bin/llvm-ranlib${twa_suffix}")

set(CMAKE_FIND_ROOT_PATH "${TWA_LLVM_MINGW}/${twa_triple}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(CMAKE_C_FLAGS_INIT "-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00")
set(CMAKE_CXX_FLAGS_INIT "-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00")

set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE_INIT "-s")
