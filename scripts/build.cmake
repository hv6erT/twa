# Builds twa on any system CMake runs on: chooses a preset of CMakePresets.json by the system and
# the words given, configures, builds, runs the trials and makes the packages, as the words ask.
# The words are plain (no dashes), since CMake reads dashed options after -P as its own.
#
#   cmake -P scripts/build.cmake [words]
#
#   debug            a build for debugging (else a release, optimized and stripped in the package)
#   tests            builds the trials as well (twa-test-core, -ui, -films, -music) and runs them
#                    from the sources (ctest)
#   package          makes the packages of a release in dist/ (refusing the switches of tal that
#                    weaken security): a tarball, or a zip and, with makensis, an installer for
#                    Windows; SHA256SUMS beside them
#   strict           the warnings of twa's own code as errors (TWA_WERROR)
#   pdfium [FILE]    PDF previews through PDFium (tal-render-pdfium beside twa): fetched by CMake,
#                    or from the archive FILE (pdfium-<system>.tgz of bblanchon/pdfium-binaries)
#   windows          on Linux, twa.exe for 64-bit Windows with MinGW-w64 (the generators of tal
#                    built for Linux first, in build/host)
#   appimage TOOL RUNTIME
#                    with package on Linux, the AppImage too, made by appimagetool at TOOL with the
#                    runtime of AppImage at RUNTIME (runtime-x86_64 of AppImage/type2-runtime)
#   tal DIR          another checkout of talcite than external/talcite
#   adapters DIR     another checkout of talcite-adapters than external/talcite-adapters
#   version TEXT     the version twa says, in place of the project's with the commit of git
#   jobs N           how many compilers, and programs of trials, at once (else as many as there
#                    are processors)
#   define NAME=VALUE
#                    a variable of CMake more (as -D gives it, and kept in that build as -D keeps
#                    it), for instance a switch of tal where the system lacks what it needs; a
#                    package refuses those that weaken security
#   dry              says the commands instead of running them
#   help             this text
#
# The presets: x64-* (MSVC) and mingw-* (g++) on Windows, linux-* on Linux, cross-windows-* from
# Linux; each in build/<preset>. Archives come through libarchive (TWA_LIBARCHIVE): on Linux the
# system's (libarchive-dev); on Windows vcpkg's, built statically from vcpkg.json when VCPKG_ROOT
# names vcpkg; from Linux for Windows without it (no libarchive for MinGW-w64 here), unless a define
# says otherwise. On Windows MSVC is taken when cl is on the PATH (the x64 Native Tools prompt of VS
# 2022), else g++. On Linux, where CXX is not set and the system's c++ is a GCC older than 14 (which
# tal refuses: it miscompiles its coroutines), a g++-16, -15 or -14 beside it is taken. Needs CMake
# 3.25 or later and Ninja.
cmake_minimum_required(VERSION 3.25)

get_filename_component(here "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

set(kind release)
set(tests OFF)
set(strict OFF)
set(pdfium OFF)
set(archive "")
set(windows OFF)
set(tal "")
set(adapters "")
set(version "")
set(jobs "")
set(tool "")
set(runtime "")
set(dry OFF)
set(defined "")

# Ends the build, saying why.
function(failed why)
  message(FATAL_ERROR "build.cmake: ${why}")
endfunction()

# The words after the script, one by one; a word that takes a value takes the next.
math(EXPR last "${CMAKE_ARGC} - 1")
set(at 0)

foreach(index RANGE 0 ${last})
  if(CMAKE_ARGV${index} STREQUAL "-P")
    math(EXPR at "${index} + 2")
    break()
  endif()
endforeach()

while(at LESS_EQUAL last)
  set(word "${CMAKE_ARGV${at}}")
  math(EXPR next "${at} + 1")
  math(EXPR after "${at} + 2")

  if(word STREQUAL "debug")
    set(kind debug)
  elseif(word STREQUAL "tests")
    set(tests ON)
  elseif(word STREQUAL "package")
    set(kind package)
  elseif(word STREQUAL "strict")
    set(strict ON)
  elseif(word STREQUAL "pdfium")
    set(pdfium ON)

    if(next LESS_EQUAL last AND EXISTS "${CMAKE_ARGV${next}}" AND NOT IS_DIRECTORY "${CMAKE_ARGV${next}}")
      get_filename_component(archive "${CMAKE_ARGV${next}}" ABSOLUTE)
      set(at ${next})
    endif()
  elseif(word STREQUAL "windows")
    set(windows ON)
  elseif(word STREQUAL "appimage")
    if(after GREATER last)
      failed("appimage wants the paths of appimagetool and of the runtime")
    endif()

    get_filename_component(tool "${CMAKE_ARGV${next}}" ABSOLUTE)
    get_filename_component(runtime "${CMAKE_ARGV${after}}" ABSOLUTE)

    if(NOT EXISTS "${tool}" OR NOT EXISTS "${runtime}")
      failed("appimage wants the paths of appimagetool and of the runtime")
    endif()

    set(at ${after})
  elseif(word STREQUAL "tal")
    if(next GREATER last)
      failed("tal wants a folder")
    endif()

    get_filename_component(tal "${CMAKE_ARGV${next}}" ABSOLUTE)
    set(at ${next})
  elseif(word STREQUAL "adapters")
    if(next GREATER last)
      failed("adapters wants a folder")
    endif()

    get_filename_component(adapters "${CMAKE_ARGV${next}}" ABSOLUTE)
    set(at ${next})
  elseif(word STREQUAL "version")
    if(next GREATER last)
      failed("version wants a text")
    endif()

    set(version "${CMAKE_ARGV${next}}")
    set(at ${next})
  elseif(word STREQUAL "jobs")
    if(next GREATER last OR NOT CMAKE_ARGV${next} MATCHES "^[1-9][0-9]*$")
      failed("jobs wants a number")
    endif()

    set(jobs "${CMAKE_ARGV${next}}")
    set(at ${next})
  elseif(word STREQUAL "define")
    if(next GREATER last OR NOT CMAKE_ARGV${next} MATCHES "^[A-Za-z_][A-Za-z0-9_]*(:[A-Z]+)?=")
      failed("define wants NAME=VALUE")
    endif()

    list(APPEND defined "-D${CMAKE_ARGV${next}}")
    set(at ${next})
  elseif(word STREQUAL "dry")
    set(dry ON)
  elseif(word STREQUAL "help")
    file(STRINGS "${CMAKE_CURRENT_LIST_FILE}" lines)

    foreach(line IN LISTS lines)
      if(NOT line MATCHES "^#")
        break()
      endif()

      string(REGEX REPLACE "^# ?" "" line "${line}")
      message("${line}")
    endforeach()

    return()
  else()
    failed("unknown word ${word} (help says them)")
  endif()

  math(EXPR at "${at} + 1")
endwhile()

# Runs the command given (or says it, dry), in the sources; one that fails ends the build.
function(ran)
  string(JOIN " " said ${ARGN})

  if(dry)
    message("${said}")

    return()
  endif()

  message(STATUS "${said}")
  execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${here}" RESULT_VARIABLE result)

  if(NOT result EQUAL 0)
    failed("failed: ${said}")
  endif()
endfunction()

# The preset: by the system and the compiler there, and the kind of build.
if(CMAKE_HOST_WIN32)
  if(windows)
    failed("windows builds from Linux; on Windows build without it")
  endif()

  find_program(msvc cl)
  find_program(gnu g++)

  if(msvc)
    set(system x64)
  elseif(gnu)
    set(system mingw)
  else()
    failed("no compiler: open the x64 Native Tools prompt of VS 2022, or put MinGW-w64 on the PATH")
  endif()
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
  set(system linux)

  if(windows)
    if(kind STREQUAL "debug")
      failed("windows builds a release or a package")
    endif()

    if(tests)
      failed("tests runs the trials here; build them for Windows without windows and run the twa-test-*.exe there")
    endif()

    find_program(mingw x86_64-w64-mingw32-g++)

    if(NOT mingw AND NOT dry)
      failed("MinGW-w64 of GCC 14 or newer is not installed")
    endif()

    set(system cross-windows)
  endif()
else()
  failed("no preset for ${CMAKE_HOST_SYSTEM_NAME}; configure by hand with CMake")
endif()

if(tool AND NOT (system STREQUAL "linux" AND kind STREQUAL "package"))
  failed("appimage goes with package on Linux")
endif()

set(preset "${system}-${kind}")
set(build "${here}/build/${preset}")

if(NOT jobs)
  cmake_host_system_information(RESULT jobs QUERY NUMBER_OF_LOGICAL_CORES)
endif()

# talcite: the one given, else the submodule, fetched by git when it is not there yet.
set(talcite "${here}/external/talcite")

if(tal)
  set(talcite "${tal}")
elseif(NOT EXISTS "${talcite}/CMakeLists.txt")
  find_program(git git)

  if(NOT git OR NOT EXISTS "${here}/.git")
    failed("no talcite in external/talcite; give one with tal")
  endif()

  ran("${git}" submodule update --init)
endif()

# On Linux, the system's c++ when it is a GCC tal takes, else the newest g++-N beside it (for twa,
# or for the generators of tal when building for Windows).
set(compilers "")

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND NOT DEFINED ENV{CXX})
  execute_process(COMMAND c++ -dumpversion OUTPUT_VARIABLE major ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE missing)
  execute_process(COMMAND c++ --version OUTPUT_VARIABLE said ERROR_QUIET)
  string(REGEX MATCH "^[0-9]+" major "${major}")

  if(NOT missing AND said MATCHES "Free Software Foundation" AND major LESS 14)
    foreach(one 16 15 14)
      find_program(newer g++-${one})

      if(newer)
        set(compilers "-DCMAKE_CXX_COMPILER=${newer}")
        message(STATUS "compiler: g++-${one} (the system's c++ is GCC ${major}, which tal refuses)")
        break()
      endif()

      unset(newer CACHE)
    endforeach()
  endif()
endif()

# From Linux for Windows: the generators of tal (tal-texts, tal-settings) for Linux first.
if(system STREQUAL "cross-windows")
  ran("${CMAKE_COMMAND}" -S "${talcite}" -B "${here}/build/host" -G Ninja -DCMAKE_BUILD_TYPE=Release -DTALCITE_TESTS=OFF -DTALCITE_DEMOS=OFF ${compilers})
  ran("${CMAKE_COMMAND}" --build "${here}/build/host" --target tal-texts tal-settings --parallel ${jobs})
endif()

# Every switch said each time, so that what an earlier build left in the cache does not stay.
set(options -DTWA_TESTS=${tests} -DTWA_WERROR=${strict} -DTAL_PDFIUM=${pdfium} "-DTAL_PDFIUM_ARCHIVE=${archive}" "-DTWA_VERSION_TEXT=${version}")

if(tal)
  list(APPEND options "-DTWA_TAL=${tal}")
endif()

if(adapters)
  list(APPEND options "-DTWA_ADAPTERS=${adapters}")
elseif(NOT EXISTS "${here}/external/talcite-adapters/CMakeLists.txt" AND EXISTS "${here}/.git")
  find_program(git git)

  if(git)
    ran("${git}" submodule update --init)
  endif()
endif()

# libarchive: vcpkg's on Windows, statically, with the C runtime linked in as twa links it; none
# from Linux for Windows. A define given after this wins.
if(system STREQUAL "cross-windows")
  list(APPEND options -DTWA_LIBARCHIVE=OFF)
elseif((system STREQUAL "x64" OR system STREQUAL "mingw") AND DEFINED ENV{VCPKG_ROOT})
  set(triplet x64-windows-static)

  if(system STREQUAL "mingw")
    set(triplet x64-mingw-static)
  endif()

  file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}" vcpkg)
  list(APPEND options "-DCMAKE_TOOLCHAIN_FILE=${vcpkg}/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=${triplet})
endif()

list(APPEND options ${defined})

if(NOT system STREQUAL "cross-windows")
  list(APPEND options ${compilers})
endif()

ran("${CMAKE_COMMAND}" --preset ${preset} ${options})
ran("${CMAKE_COMMAND}" --build --preset ${preset} --parallel ${jobs})

if(tests)
  ran("${CMAKE_CTEST_COMMAND}" --preset ${preset} --parallel ${jobs})
endif()

if(kind STREQUAL "package")
  ran("${CMAKE_CPACK_COMMAND}" --preset ${preset})

  if(NOT dry)
    file(REMOVE_RECURSE "${here}/dist/_CPack_Packages")
  endif()

  set(after_package -DBUILD=${build} -DDIST=${here}/dist -DSOURCE=${here})

  if(tool)
    list(APPEND after_package -DAPPIMAGETOOL=${tool} -DAPPIMAGERUNTIME=${runtime})
  endif()

  ran("${CMAKE_COMMAND}" ${after_package} -P "${here}/cmake/package.cmake")
endif()

if(system STREQUAL "x64" OR system STREQUAL "mingw" OR system STREQUAL "cross-windows")
  message(STATUS "done: ${build}/twa.exe")
else()
  message(STATUS "done: ${build}/twa")
endif()
