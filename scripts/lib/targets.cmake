# Build targets. Each one names its system and processor, its toolchain and the packages it produces.
#
# - Windows 10–11 and Windows 7–8.1: llvm-mingw, cross-compiled from any host. The UCRT environment
#   for 10–11, msvcrt for 7–8.1 (Windows 7 has UCRT only with update KB2999226). Windows 10 headers
#   for both: the program itself checks what the system lacks (VT console, X25519 in CNG, AF_UNIX).
# - Linux: Zig, glibc 2.31; one binary for Debian, Ubuntu, Mint, Fedora and RHEL/Alma/Rocky 9.
#   libc++ is linked statically, OpenSSL 3 comes from the system.
# - FreeBSD 14 and 15: Zig, separately for each branch (FreeBSD packages are per branch), OpenSSL
#   from the base system of that branch.
# - macOS 11+: universal arm64 + x86_64 binary, Apple clang, only on a Mac (Apple SDK license).
#   The script exists, but the target has not been built or tested.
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
    message(FATAL_ERROR "Unknown target ${name}. Targets: ${listed}.")
  endif()

  get_property(value GLOBAL PROPERTY twa_target_${name}_${key})

  set(${result} "${value}" PARENT_SCOPE)
endfunction()

# Whether this host can build the target. Everything except macOS cross-compiles from Linux and
# Windows (x86_64, and aarch64 where the toolchain has a build for that processor); macOS builds only
# on a Mac.
function(twa_target_buildable name result why)
  twa_target_get(${name} TOOLCHAIN toolchain)

  set(${result} TRUE PARENT_SCOPE)
  set(${why} "" PARENT_SCOPE)

  if(toolchain STREQUAL "apple")
    if(NOT twa_host_os STREQUAL "darwin")
      set(${result} FALSE PARENT_SCOPE)
      set(${why} "macOS builds only on a Mac (Apple SDK license)" PARENT_SCOPE)
    endif()

    return()
  endif()

  if(toolchain MATCHES "^llvm-mingw" AND NOT (twa_host_arch STREQUAL "x86_64" AND twa_host_os MATCHES "^(linux|windows)$"))
    set(${result} FALSE PARENT_SCOPE)
    set(${why} "llvm-mingw is pinned for Linux and Windows x86_64 hosts" PARENT_SCOPE)
  endif()

  if(toolchain STREQUAL "zig" AND NOT twa_host_os MATCHES "^(linux|windows)$")
    set(${result} FALSE PARENT_SCOPE)
    set(${why} "Zig is pinned for Linux and Windows hosts" PARENT_SCOPE)
  endif()
endfunction()

# How to run the target's tests on this host: "native", "wine", or empty (with a reason).
function(twa_target_runner name result why)
  twa_target_get(${name} SYSTEM system)
  twa_target_get(${name} ARCH arch)

  set(${result} "" PARENT_SCOPE)
  set(${why} "" PARENT_SCOPE)

  if(system STREQUAL "macos")
    if(twa_host_os STREQUAL "darwin")
      set(${result} native PARENT_SCOPE)
    else()
      set(${why} "only on a Mac" PARENT_SCOPE)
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

    set(${why} "no Wine on this host" PARENT_SCOPE)
    return()
  endif()

  set(${why} "this host cannot run programs for ${system} ${arch}" PARENT_SCOPE)
endfunction()
