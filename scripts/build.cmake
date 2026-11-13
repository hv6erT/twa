# Builds twa releases for all systems: one script on a Linux or Windows host (and on a Mac for
# macOS), without virtual machines wherever possible.
#
#   cmake -P scripts/build.cmake <target>... [options]
#   cmake -P scripts/build.cmake list
#
# Targets: windows-x86_64, windows-aarch64, windows7-x86_64, linux-x86_64, linux-aarch64,
# freebsd14-x86_64, freebsd14-aarch64, freebsd15-x86_64, freebsd15-aarch64, macos-universal,
# and `all`: every target this host can build.
#
# Options:
#   --steps=fetch,build,test,package   which steps to run (default: all of them, in order)
#   --out=<dir>                        where to build (default: out/release next to the sources)
#   --jobs=<n>                         how many jobs at once (default: the number of cores)
#   --contact=<address>                contact in the User-Agent (like TWA_CONTACT in CMake)
#   --maintainer=<who>                 maintainer of .deb/.rpm/.pkg (default: the author, "hv6erT")
#   --no-tests                         neither build nor run the tests
#
# The script downloads the tools (llvm-mingw, Zig, Ninja, nfpm, NSIS) and what OpenSSL needs by
# itself, each with a pinned SHA-256 digest (scripts/lib/deps.cmake), into out/release/cache and
# out/release/tools. Nothing is installed into the system. Only CMake 3.21+ is needed, plus Wine
# for the Windows tests on Linux.
cmake_minimum_required(VERSION 3.21)

get_filename_component(twa_scripts "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
get_filename_component(twa_source "${twa_scripts}/.." ABSOLUTE)

include("${twa_scripts}/lib/common.cmake")
include("${twa_scripts}/lib/deps.cmake")
include("${twa_scripts}/lib/targets.cmake")
include("${twa_scripts}/lib/openssl.cmake")
include("${twa_scripts}/lib/package.cmake")
include("${twa_scripts}/lib/windows7.cmake")

twa_detect_host()

# --- Command line ---------------------------------------------------------------------------------------
set(wanted "")
set(steps fetch build test package)
set(twa_out "${twa_source}/out/release")
set(jobs ${twa_host_cores})
set(contact "$ENV{TWA_CONTACT}")
set(maintainer "${twa_author}")
set(with_tests TRUE)

math(EXPR last "${CMAKE_ARGC} - 1")

set(after_script FALSE)

foreach(at RANGE 0 ${last})
  set(one "${CMAKE_ARGV${at}}")

  if(NOT after_script)
    if(one STREQUAL "-P")
      math(EXPR script_at "${at} + 1")
    endif()

    if(DEFINED script_at AND at EQUAL script_at)
      set(after_script TRUE)
    endif()

    continue()
  endif()

  if(one MATCHES "^--steps=(.*)$")
    string(REPLACE "," ";" steps "${CMAKE_MATCH_1}")
  elseif(one MATCHES "^--out=(.*)$")
    get_filename_component(twa_out "${CMAKE_MATCH_1}" ABSOLUTE)
  elseif(one MATCHES "^--jobs=([0-9]+)$")
    set(jobs ${CMAKE_MATCH_1})
  elseif(one MATCHES "^--contact=(.*)$")
    set(contact "${CMAKE_MATCH_1}")
  elseif(one MATCHES "^--maintainer=(.*)$")
    set(maintainer "${CMAKE_MATCH_1}")
  elseif(one STREQUAL "--no-tests")
    set(with_tests FALSE)
  elseif(one MATCHES "^-")
    message(FATAL_ERROR "Unknown option ${one}. The options are described at the top of scripts/build.cmake.")
  else()
    list(APPEND wanted "${one}")
  endif()
endforeach()

foreach(step IN LISTS steps)
  if(NOT step MATCHES "^(fetch|build|test|package)$")
    message(FATAL_ERROR "Unknown step ${step}. Steps: fetch, build, test, package.")
  endif()
endforeach()

if(NOT with_tests)
  list(REMOVE_ITEM steps test)
endif()

set(twa_cache "${twa_out}/cache")
set(twa_tools "${twa_out}/tools")
set(twa_packages "${twa_out}/packages")

get_property(all_targets GLOBAL PROPERTY twa_targets)

if(wanted STREQUAL "list" OR NOT wanted)
  message("Host: ${twa_host_os} ${twa_host_arch}, cores: ${twa_host_cores}.")
  message("Targets (builds / tests):")

  foreach(name IN LISTS all_targets)
    twa_target_buildable(${name} can why)
    twa_target_runner(${name} runner run_why)

    if(can)
      set(build_said "yes")
    else()
      set(build_said "no, ${why}")
    endif()

    if(runner)
      set(run_said "${runner}")
    else()
      set(run_said "no, ${run_why}")
    endif()

    message("  ${name}: ${build_said} / ${run_said}")
  endforeach()

  if(NOT wanted)
    message("\nUsage: cmake -P scripts/build.cmake <target>... [--steps=...]; the options are described at the top of the script.")
  endif()

  return()
endif()

if(wanted STREQUAL "all")
  set(wanted "")

  foreach(name IN LISTS all_targets)
    twa_target_buildable(${name} can why)

    if(can)
      list(APPEND wanted ${name})
    else()
      message(STATUS "Skipping ${name}: ${why}.")
    endif()
  endforeach()
endif()

# --- Sources and version ----------------------------------------------------------------------------------
get_filename_component(talcite_dir "${twa_source}/../talcite" ABSOLUTE)
get_filename_component(adapters_dir "${twa_source}/../talcite-adapters" ABSOLUTE)

foreach(needed "${talcite_dir}" "${adapters_dir}")
  if(NOT EXISTS "${needed}/CMakeLists.txt")
    message(FATAL_ERROR "Cannot find ${needed}: talcite and talcite-adapters must lie next to twa.")
  endif()
endforeach()

file(STRINGS "${twa_source}/CMakeLists.txt" declared REGEX "^project\\(twa VERSION [0-9.]+")
string(REGEX REPLACE "^project\\(twa VERSION ([0-9.]+).*$" "\\1" twa_version "${declared}")

if(NOT twa_version MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "Could not read the twa version from CMakeLists.txt.")
endif()

# --- Host tools ---------------------------------------------------------------------------------------------
function(twa_host_tool kind result)
  if(twa_host_os STREQUAL "darwin")
    set(host darwin)
  else()
    set(host ${twa_host_os}-${twa_host_arch})
  endif()

  if(kind STREQUAL "ninja")
    twa_unpack(ninja-${host} where)
    set(made "${where}/ninja${twa_exe}")
  elseif(kind STREQUAL "zig")
    twa_unpack(zig-${host} where)
    set(made "${where}/ziglang/zig${twa_exe}")
  elseif(kind MATCHES "^llvm-mingw-")
    twa_unpack(${kind}-${host} where)
    twa_single_dir("${where}" made)
  elseif(kind STREQUAL "nfpm")
    twa_unpack(nfpm-${host} where)
    set(made "${where}/nfpm${twa_exe}")
  else()
    message(FATAL_ERROR "Unknown tool ${kind}.")
  endif()

  # A zip archive does not carry execute permissions, so after unpacking outside Windows the program
# has to be marked executable.
  if(NOT kind MATCHES "^llvm-mingw-" AND NOT CMAKE_HOST_WIN32)
    file(CHMOD "${made}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
  endif()

  set(${result} "${made}" PARENT_SCOPE)
endfunction()

# --- The generators for the host -----------------------------------------------------------------------------
# A cross build cannot run what it builds, while the build of twa runs talcite's generators of texts
# and settings (tal-texts, tal-settings). So they are built first for this host, with Zig as the
# compiler for the host's own system, and each cross target gets them as TAL_TEXTS and
# TAL_SETTINGS. Ninja makes them again only when talcite changed.
function(twa_host_generators texts settings)
  twa_host_tool(ninja ninja)
  twa_host_tool(zig zig)

  set(where "${twa_out}/host-generators")
  set(toolchain_file "${where}/toolchain.cmake")

  file(MAKE_DIRECTORY "${where}")
  file(WRITE "${toolchain_file}"
       "set(TWA_ZIG \"${zig}\")\n"
       "include(\"${twa_scripts}/toolchains/zig-host.cmake\")\n")

  set(environment "ZIG_GLOBAL_CACHE_DIR=${twa_cache}/zig" "ZIG_LOCAL_CACHE_DIR=${where}/zig-cache")

  twa_run(COMMAND "${CMAKE_COMMAND}" -S "${talcite_dir}" -B "${where}/build" -G Ninja "-DCMAKE_MAKE_PROGRAM=${ninja}"
                  -DCMAKE_BUILD_TYPE=Release -DTALCITE_TESTS=OFF -DTALCITE_DEMOS=OFF "-DCMAKE_TOOLCHAIN_FILE=${toolchain_file}"
          ENVIRONMENT ${environment})

  twa_run(COMMAND "${CMAKE_COMMAND}" --build "${where}/build" --target tal-texts tal-settings --parallel ${jobs} ENVIRONMENT ${environment})

  set(${texts} "${where}/build/bin/tal-texts${twa_exe}" PARENT_SCOPE)
  set(${settings} "${where}/build/bin/tal-settings${twa_exe}" PARENT_SCOPE)
endfunction()

# --- One target ---------------------------------------------------------------------------------------------
function(twa_one name)
  twa_target_buildable(${name} can why)

  if(NOT can)
    message(FATAL_ERROR "${name} cannot be built on this host: ${why}.")
  endif()

  twa_target_get(${name} SYSTEM system)
  twa_target_get(${name} ARCH arch)
  twa_target_get(${name} TOOLCHAIN toolchain)
  twa_target_get(${name} ZIG zig_target)
  twa_target_get(${name} FREEBSD branch)
  twa_target_get(${name} PACKAGES packages)

  set(root "${twa_out}/${name}")
  set(build "${root}/build")
  set(stage "${root}/stage")

  file(MAKE_DIRECTORY "${root}")

  message(STATUS "=== ${name} (${system} ${arch}) ===")

  set(environment "")
  set(configure "")

  if("fetch" IN_LIST steps OR "build" IN_LIST steps)
    twa_host_tool(ninja ninja)

    set(toolchain_file "${root}/toolchain.cmake")

    if(toolchain MATCHES "^llvm-mingw-")
      twa_host_tool(${toolchain} llvm)

      file(WRITE "${toolchain_file}"
           "set(TWA_LLVM_MINGW \"${llvm}\")\n"
           "set(TWA_WINDOWS_ARCH ${arch})\n"
           "include(\"${twa_scripts}/toolchains/llvm-mingw.cmake\")\n")

      list(APPEND configure "-DCMAKE_TOOLCHAIN_FILE=${toolchain_file}")
    elseif(toolchain STREQUAL "zig")
      twa_host_tool(zig zig)

      if(system STREQUAL "linux")
        set(system_name Linux)
      else()
        set(system_name FreeBSD)
      endif()

      file(WRITE "${toolchain_file}"
           "set(TWA_ZIG \"${zig}\")\n"
           "set(TWA_ZIG_TARGET ${zig_target})\n"
           "set(TWA_SYSTEM_NAME ${system_name})\n"
           "set(TWA_SYSTEM_PROCESSOR ${arch})\n"
           "include(\"${twa_scripts}/toolchains/zig.cmake\")\n")

      list(APPEND configure "-DCMAKE_TOOLCHAIN_FILE=${toolchain_file}")

      # Zig's cache lives in the build tree, not in the home directory.
      list(APPEND environment "ZIG_GLOBAL_CACHE_DIR=${twa_cache}/zig" "ZIG_LOCAL_CACHE_DIR=${build}/zig-cache")

      set(ENV{ZIG_GLOBAL_CACHE_DIR} "${twa_cache}/zig")

      if(system STREQUAL "linux")
        twa_openssl_linux("${zig}" "${zig_target}" "${root}/openssl" openssl)
      else()
        twa_openssl_freebsd(${branch} ${arch} "${root}/openssl" openssl)
      endif()

      list(APPEND configure ${openssl})
    elseif(toolchain STREQUAL "apple")
      set(deployment 11.0)

      twa_openssl_macos("${root}/openssl" ${deployment} openssl)

      list(APPEND configure "-DCMAKE_OSX_ARCHITECTURES=arm64\\;x86_64" "-DCMAKE_OSX_DEPLOYMENT_TARGET=${deployment}" ${openssl})
    endif()
  endif()

  if("build" IN_LIST steps)
    if(toolchain MATCHES "^llvm-mingw-" OR toolchain STREQUAL "zig")
      twa_host_generators(texts settings)

      list(APPEND configure "-DTAL_TEXTS=${texts}" "-DTAL_SETTINGS=${settings}")
    endif()

    if(with_tests)
      set(tests ON)
    else()
      set(tests OFF)
    endif()

    twa_run(COMMAND "${CMAKE_COMMAND}" -S "${twa_source}" -B "${build}" -G Ninja "-DCMAKE_MAKE_PROGRAM=${ninja}"
                    -DCMAKE_BUILD_TYPE=Release "-DTALCITE_DIR=${talcite_dir}" "-DTALCITE_ADAPTERS_DIR=${adapters_dir}"
                    -DTWA_TESTS=${tests} -DTALCITE_TESTS=${tests} -DADAPTERS_TESTS=${tests} -DTALCITE_DEMOS=OFF
                    "-DTWA_CONTACT=${contact}" ${configure}
            ENVIRONMENT ${environment})

    twa_run(COMMAND "${CMAKE_COMMAND}" --build "${build}" --parallel ${jobs} ENVIRONMENT ${environment})

    if(toolchain STREQUAL "llvm-mingw-msvcrt")
      twa_windows7_imports("${llvm}" "${build}")
    endif()
  endif()

  if("test" IN_LIST steps)
    twa_test(${name} "${build}")
  endif()

  if("package" IN_LIST steps)
    file(REMOVE_RECURSE "${stage}")
    twa_run(COMMAND "${CMAKE_COMMAND}" --install "${build}" --prefix "${stage}")

    if(toolchain STREQUAL "apple")
      file(COPY "${root}/openssl/universal/LICENSE.txt" DESTINATION "${stage}/share/doc/twa/openssl")
    endif()

    foreach(kind IN LISTS packages)
      twa_package(${kind} ${name} "${stage}" "${root}")
    endforeach()
  endif()
endfunction()

# --- Tests ------------------------------------------------------------------------------------------------
# Three suites: twa, talcite and the adapters. Natively each one has to pass in full.
#
# Under Wine some tests fail because of Wine itself (replacing an open file, watching a tree, access
# control lists); scripts/wine-known.txt lists them with the reasons. This step forgives and lists
# those. It reruns every other failure on its own (`--only`) up to two times, because timing under
# Wine can be unsteady. A test that still fails stops the build.

# Test names contain semicolons and square brackets, which CMake lists cannot hold, so control
# characters stand in for them while the names are processed.
string(ASCII 1 twa_semicolon)
string(ASCII 2 twa_open)
string(ASCII 3 twa_close)

function(twa_hidden text result)
  string(REPLACE ";" "${twa_semicolon}" text "${text}")
  string(REPLACE "[" "${twa_open}" text "${text}")
  string(REPLACE "]" "${twa_close}" text "${text}")
  string(REPLACE "\r" "" text "${text}")
  set(${result} "${text}" PARENT_SCOPE)
endfunction()

function(twa_shown text result)
  string(REPLACE "${twa_semicolon}" ";" text "${text}")
  string(REPLACE "${twa_open}" "[" text "${text}")
  string(REPLACE "${twa_close}" "]" text "${text}")
  set(${result} "${text}" PARENT_SCOPE)
endfunction()

# The "suite: name" lines of wine-known.txt, without the comments.
function(twa_wine_known result)
  file(READ "${twa_scripts}/wine-known.txt" text)
  twa_hidden("${text}" text)
  string(REPLACE "\n" ";" lines "${text}")

  set(known "")

  foreach(line IN LISTS lines)
    if(line MATCHES "^[a-z-]+: .+$")
      list(APPEND known "${line}")
    endif()
  endforeach()

  set(${result} "${known}" PARENT_SCOPE)
endfunction()

# One run of a suite (or of a single test). Returns the exit code, whether the suite reached the
# summary (without it the program died mid-run and the failure names do not tell everything), and
# the names of the failed tests, with control characters standing in (see twa_hidden).
function(twa_suite_run runner program where code ended failed)
  set(command "${program}" ${ARGN})

  if(runner STREQUAL "wine")
    set(prefix "${twa_cache}/wine")
    file(MAKE_DIRECTORY "${prefix}")

    set(command "${CMAKE_COMMAND}" -E env "WINEPREFIX=${prefix}" "WINEDEBUG=-all" "LANG=C.UTF-8" "LC_ALL=C.UTF-8"
                wine ${command})
  endif()

  execute_process(COMMAND ${command} WORKING_DIRECTORY "${where}" RESULT_VARIABLE told OUTPUT_VARIABLE said
                  ERROR_VARIABLE said ECHO_OUTPUT_VARIABLE ECHO_ERROR_VARIABLE)

  if(runner STREQUAL "wine")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "WINEPREFIX=${prefix}" wineserver -k)
  endif()

  twa_hidden("${said}" said)
  string(REPLACE "\n" ";" lines "${said}")

  set(fell "")
  set(summed FALSE)

  foreach(line IN LISTS lines)
    if(line MATCHES "^  FAIL  (.+)$")
      list(APPEND fell "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^Passed [0-9]+ of [0-9]+\\.$")
      set(summed TRUE)
    endif()
  endforeach()

  set(${code} ${told} PARENT_SCOPE)
  set(${ended} ${summed} PARENT_SCOPE)
  set(${failed} "${fell}" PARENT_SCOPE)
endfunction()

function(twa_test name build)
  twa_target_runner(${name} runner why)

  if(NOT runner)
    message(STATUS "Tests of ${name} skipped: ${why}.")
    return()
  endif()

  if(runner STREQUAL "wine")
    twa_wine_known(known)
  endif()

  set(broken "")
  set(forgiven "")
  set(shaky "")

  foreach(suite twa-test talcite-test talcite-adapters-test)
    file(GLOB_RECURSE found "${build}/${suite}" "${build}/${suite}.exe")
    list(FILTER found EXCLUDE REGEX "/CMakeFiles/")

    if(NOT found)
      message(STATUS "No ${suite} in ${build}.")
      list(APPEND broken "${suite}: not built")
      continue()
    endif()

    list(GET found 0 program)
    get_filename_component(where "${program}" DIRECTORY)

    message(STATUS "Tests of ${name}: ${suite} (${runner})")

    twa_suite_run(${runner} "${program}" "${where}" code ended fell)

    if(code EQUAL 0)
      continue()
    endif()

    if(NOT ended OR NOT fell)
      list(APPEND broken "${suite}: exited with code ${code} without reaching the summary or without naming a failure")
      continue()
    endif()

    if(NOT runner STREQUAL "wine")
      foreach(one IN LISTS fell)
        list(APPEND broken "${suite}: ${one}")
      endforeach()

      continue()
    endif()

    foreach(one IN LISTS fell)
      if("${suite}: ${one}" IN_LIST known)
        list(APPEND forgiven "${suite}: ${one}")
        continue()
      endif()

      twa_shown("${one}" asked)

      set(again 1)

      foreach(turn 1 2)
        message(STATUS "Rerunning on its own (${turn}/2): ${asked}")

        twa_suite_run(${runner} "${program}" "${where}" again again_ended ignored --only "${asked}")

        if(again EQUAL 0)
          break()
        endif()
      endforeach()

      if(again EQUAL 0)
        list(APPEND shaky "${suite}: ${one}")
      else()
        list(APPEND broken "${suite}: ${one}")
      endif()
    endforeach()
  endforeach()

  foreach(kind forgiven shaky)
    if(NOT ${kind})
      continue()
    endif()

    if(kind STREQUAL "forgiven")
      set(heading "Failed under Wine because of Wine itself (wine-known.txt)")
    else()
      set(heading "Failed under Wine and passed on a rerun")
    endif()

    list(JOIN ${kind} "\n  " listed)
    twa_shown("${listed}" listed)
    message(STATUS "${heading}:\n  ${listed}")
  endforeach()

  if(broken)
    list(JOIN broken "\n  " listed)
    twa_shown("${listed}" listed)
    message(FATAL_ERROR "Tests of ${name} failed:\n  ${listed}\nNo packages are made from this build.")
  endif()
endfunction()

foreach(name IN LISTS wanted)
  twa_one(${name})
endforeach()

if("package" IN_LIST steps)
  message(STATUS "Packages in ${twa_packages}")
endif()
