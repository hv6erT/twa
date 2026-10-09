# Cele budowy. Każdy mówi, dla jakiego systemu i procesora, jakim toolchainem i w jakie paczki.
#
# - Windows 10–11 i Windows 7–8.1: llvm-mingw, krzyżowo z każdego hosta. Dla 10–11 środowisko UCRT,
#   dla 7–8.1 msvcrt (UCRT jest na Windows 7 tylko z aktualizacją KB2999226). Nagłówki Windows 10
#   w obu: program sam sprawdza, czego system nie ma (konsola VT, X25519 w CNG, AF_UNIX).
# - Linux: Zig, glibc 2.31 — jedna binarka dla Debiana, Ubuntu, Minta, Fedory i RHEL/Almy/Rocky 9.
#   libc++ wchodzi statycznie, OpenSSL 3 z systemu.
# - FreeBSD 14 i 15: Zig, osobno na każdą gałąź (paczki FreeBSD są per gałąź), OpenSSL z systemu
#   bazowego tej gałęzi.
# - macOS 11+: binarka uniwersalna arm64 + x86_64, Apple clang, tylko na Macu (licencja SDK Apple).
#   Skrypt jest, ale cel nie był budowany ani sprawdzany.
function(twa_target name)
  cmake_parse_arguments(PARSE_ARGV 1 one "" "SYSTEM;ARCH;TOOLCHAIN;ZIG;FREEBSD" "PACKAGES")

  set_property(GLOBAL APPEND PROPERTY twa_targets ${name})

  foreach(key SYSTEM ARCH TOOLCHAIN ZIG FREEBSD PACKAGES)
    set_property(GLOBAL PROPERTY twa_target_${name}_${key} "${one_${key}}")
  endforeach()
endfunction()

twa_target(windows-x86_64   SYSTEM windows ARCH x86_64  TOOLCHAIN llvm-mingw-ucrt   PACKAGES zip nsis)
twa_target(windows-aarch64  SYSTEM windows ARCH aarch64 TOOLCHAIN llvm-mingw-ucrt   PACKAGES zip nsis)
twa_target(windows7-x86_64  SYSTEM windows ARCH x86_64  TOOLCHAIN llvm-mingw-msvcrt PACKAGES zip nsis)

twa_target(linux-x86_64     SYSTEM linux   ARCH x86_64  TOOLCHAIN zig ZIG x86_64-linux-gnu.2.31  PACKAGES txz deb rpm)
twa_target(linux-aarch64    SYSTEM linux   ARCH aarch64 TOOLCHAIN zig ZIG aarch64-linux-gnu.2.31 PACKAGES txz deb rpm)

twa_target(freebsd14-x86_64  SYSTEM freebsd ARCH x86_64  TOOLCHAIN zig ZIG x86_64-freebsd.14.0  FREEBSD 14 PACKAGES txz pkg)
twa_target(freebsd14-aarch64 SYSTEM freebsd ARCH aarch64 TOOLCHAIN zig ZIG aarch64-freebsd.14.0 FREEBSD 14 PACKAGES txz pkg)
twa_target(freebsd15-x86_64  SYSTEM freebsd ARCH x86_64  TOOLCHAIN zig ZIG x86_64-freebsd.15.0  FREEBSD 15 PACKAGES txz pkg)
twa_target(freebsd15-aarch64 SYSTEM freebsd ARCH aarch64 TOOLCHAIN zig ZIG aarch64-freebsd.15.0 FREEBSD 15 PACKAGES txz pkg)

twa_target(macos-universal  SYSTEM macos   ARCH universal TOOLCHAIN apple PACKAGES txz dmg pkg)

function(twa_target_get name key result)
  get_property(known GLOBAL PROPERTY twa_targets)

  if(NOT name IN_LIST known)
    list(JOIN known ", " listed)
    message(FATAL_ERROR "Nie znam celu ${name}. Cele: ${listed}.")
  endif()

  get_property(value GLOBAL PROPERTY twa_target_${name}_${key})

  set(${result} "${value}" PARENT_SCOPE)
endfunction()

# Czy ten host zbuduje cel. Wszystko poza macOS buduje się krzyżowo z Linuksa i Windows (x86_64
# i aarch64 tam, gdzie toolchain ma wersję na ten procesor); macOS — tylko na Macu.
function(twa_target_buildable name result why)
  twa_target_get(${name} TOOLCHAIN toolchain)

  set(${result} TRUE PARENT_SCOPE)
  set(${why} "" PARENT_SCOPE)

  if(toolchain STREQUAL "apple")
    if(NOT twa_host_os STREQUAL "darwin")
      set(${result} FALSE PARENT_SCOPE)
      set(${why} "macOS buduje się tylko na Macu (licencja SDK Apple)" PARENT_SCOPE)
    endif()

    return()
  endif()

  if(toolchain MATCHES "^llvm-mingw" AND NOT (twa_host_arch STREQUAL "x86_64" AND twa_host_os MATCHES "^(linux|windows)$"))
    set(${result} FALSE PARENT_SCOPE)
    set(${why} "llvm-mingw przypięty dla hostów Linux i Windows x86_64" PARENT_SCOPE)
  endif()

  if(toolchain STREQUAL "zig" AND NOT twa_host_os MATCHES "^(linux|windows)$")
    set(${result} FALSE PARENT_SCOPE)
    set(${why} "Zig przypięty dla hostów Linux i Windows" PARENT_SCOPE)
  endif()
endfunction()

# Czym uruchomić próby celu na tym hoście: "native", "wine" albo nic (z powodem).
function(twa_target_runner name result why)
  twa_target_get(${name} SYSTEM system)
  twa_target_get(${name} ARCH arch)

  set(${result} "" PARENT_SCOPE)
  set(${why} "" PARENT_SCOPE)

  if(system STREQUAL "macos")
    if(twa_host_os STREQUAL "darwin")
      set(${result} native PARENT_SCOPE)
    else()
      set(${why} "tylko na Macu" PARENT_SCOPE)
    endif()

    return()
  endif()

  set(same_os FALSE)

  if((system STREQUAL "windows" AND twa_host_os STREQUAL "windows") OR (system STREQUAL twa_host_os))
    set(same_os TRUE)
  endif()

  if(same_os AND arch STREQUAL twa_host_arch)
    set(${result} native PARENT_SCOPE)
    return()
  endif()

  if(system STREQUAL "windows" AND arch STREQUAL "x86_64" AND twa_host_os STREQUAL "linux" AND twa_host_arch STREQUAL "x86_64")
    twa_which(wine found)

    if(found)
      set(${result} wine PARENT_SCOPE)
      return()
    endif()

    set(${why} "brak Wine na tym hoście" PARENT_SCOPE)
    return()
  endif()

  set(${why} "ten host nie uruchomi programów dla ${system} ${arch}" PARENT_SCOPE)
endfunction()
