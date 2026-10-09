# Windows z llvm-mingw (clang, lld, libc++, mingw-w64). Ustawia ten, kto włącza plik (toolchain
# złożony przez scripts/build.cmake albo własny):
#   TWA_LLVM_MINGW — katalog llvm-mingw (z bin/ w środku),
#   TWA_WINDOWS_ARCH — x86_64 albo aarch64.
#
# Nagłówki mingw-w64 chowają nowsze deklaracje za _WIN32_WINNT, a llvm-mingw ma domyślnie 0x601
# (Windows 7). Kod sięga po stałe Windows 10 (CNG z krzywą 25519, łańcuch świadectw) i sam sprawdza,
# czy system je ma — więc nagłówki Windows 10 w obu wariantach; czego starszy system nie ma, pilnuje
# przegląd importów, nie nagłówek.
#
# Wszystko statycznie (`-static`): libc++, libunwind i winpthreads wchodzą do programu, obok niego
# nie leży żadna DLL spoza systemu.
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
