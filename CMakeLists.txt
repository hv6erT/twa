# 3.21 gives `PROJECT_IS_TOP_LEVEL` and the policies up to that version, including CMP0091, which
# selects the MSVC runtime library through CMAKE_MSVC_RUNTIME_LIBRARY. Visual Studio 2022 ships a
# newer CMake.
cmake_minimum_required(VERSION 3.21)

# A Debug build puts its debug information into the object files (/Z7) instead of a program
# database written through the mspdbsrv server (/ZI): the server outlives a build in Visual Studio,
# and its heap grows from build to build until the compiler runs out of heap space (C1060), however
# much memory is free. The price is Edit and Continue; the linker still writes the .pdb.
if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)

  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
      "$<$<CONFIG:Debug>:Embedded>$<$<CONFIG:RelWithDebInfo>:ProgramDatabase>")
endif()

project(twa VERSION 0.1.0 LANGUAGES CXX)

# A single-configuration generator (Make, Ninja) without a build type builds with neither
# optimization nor symbols, which suits neither a release nor a test run. The default is Release,
# but only when the project is built on its own; as a subdirectory it takes the type from the
# project that includes it.
get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

if(PROJECT_IS_TOP_LEVEL AND NOT multi AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# A compiler working on a large source takes gigabytes of memory, and Ninja starts as many compilers
# as there are cores: with many cores and not as much memory they run out of it together (MSVC stops
# with C1060, out of heap space, however much memory the system shows free). So compiling goes
# through a pool sized by the memory: one compiler per TWA_COMPILE_MEMORY_MIB of physical memory,
# at least one. Only the project built on its own sets the pool, for its subdirectories too; only
# Ninja has pools, and other generators ignore them.
if(PROJECT_IS_TOP_LEVEL)
  set(TWA_COMPILE_MEMORY_MIB 2048 CACHE STRING "Memory one compiler may take, in MiB; sizes the pool of compiling jobs")

  if(NOT TWA_COMPILE_MEMORY_MIB MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "TWA_COMPILE_MEMORY_MIB must be a whole number of MiB greater than zero, not \"${TWA_COMPILE_MEMORY_MIB}\".")
  endif()

  cmake_host_system_information(RESULT memory QUERY TOTAL_PHYSICAL_MEMORY)
  math(EXPR compilers "${memory} / ${TWA_COMPILE_MEMORY_MIB}")

  if(compilers LESS 1)
    set(compilers 1)
  endif()

  set_property(GLOBAL APPEND PROPERTY JOB_POOLS compiling=${compilers})
  set(CMAKE_JOB_POOL_COMPILE compiling)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32)
  add_compile_definitions(NOMINMAX)
endif()

# A COFF object file holds at most 65,279 sections, and a large translation unit full of templates
# (a test file with many trials, the matching code) goes past that in a Debug build: MSVC stops with
# C1128, MinGW's assembler with "too many sections". /bigobj and -mbig-obj lift the limit; the
# object files only grow a little.
if(MSVC)
  add_compile_options(/utf-8 /bigobj)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
elseif(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  add_compile_options(-Wa,-mbig-obj)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

foreach(chosen IN LISTS CMAKE_CONFIGURATION_TYPES)
  string(TOUPPER "${chosen}" loud)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${loud} "${CMAKE_BINARY_DIR}/bin")
endforeach()

option(TWA_TESTS "Build the tests" OFF)

# talcite comes in as a subdirectory, not as an installed package: the two are developed side by
# side, and the library is rebuilt together with the program rather than after a manual install.
set(TALCITE_DIR "${PROJECT_SOURCE_DIR}/../talcite" CACHE PATH "Directory of the talcite library")

if(NOT EXISTS "${TALCITE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Cannot find the talcite library in \"${TALCITE_DIR}\". "
                      "Give its directory with -DTALCITE_DIR=...")
endif()

# The library's demo programs are not part of the program's build, so they are forced off. The
# library's tests are off by default too, but `-DTALCITE_TESTS=ON` turns them on: the build script
# (scripts/build.cmake) runs them with the same toolchain as the program, because only that shows
# that talcite works with this standard library.
set(TALCITE_DEMOS OFF CACHE BOOL "" FORCE)
set(TALCITE_TESTS OFF CACHE BOOL "Build the tests of the talcite library")

add_subdirectory("${TALCITE_DIR}" talcite)

# Adapters to third-party libraries live next door, in talcite-adapters: talcite contains no
# third-party code, and twa takes from that project the targets it uses, such as pugixml for NFO and
# stb for images. The `talcite` target already exists, so talcite-adapters does not add it again.
set(TALCITE_ADAPTERS_DIR "${PROJECT_SOURCE_DIR}/../talcite-adapters"
    CACHE PATH "Directory of the talcite-adapters project")

if(NOT EXISTS "${TALCITE_ADAPTERS_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Cannot find the talcite-adapters project in \"${TALCITE_ADAPTERS_DIR}\". "
                      "Give its directory with -DTALCITE_ADAPTERS_DIR=...")
endif()

set(ADAPTERS_PUGIXML ON CACHE BOOL "" FORCE)
set(ADAPTERS_NLOHMANN ON CACHE BOOL "" FORCE)
set(ADAPTERS_STB ON CACHE BOOL "" FORCE)
set(ADAPTERS_TAGS ON CACHE BOOL "" FORCE)

# Unpacking gzip for the IMDb data sets: miniz, vendored in talcite-adapters.
set(ADAPTERS_MINIZ ON CACHE BOOL "" FORCE)

# TLS for the metadata sources: Schannel, built into the system, on Windows; the distribution's
# OpenSSL elsewhere. The user neither installs nor points to anything.
if(WIN32)
  set(ADAPTERS_SCHANNEL ON CACHE BOOL "" FORCE)
  set(TWA_TLS talcite-schannel)
else()
  set(ADAPTERS_OPENSSL ON CACHE BOOL "" FORCE)
  set(TWA_TLS talcite-openssl)
endif()

# Ciphers of the sharing channel (X25519, AES-GCM, HKDF): CNG on Windows; elsewhere the same
# libcrypto that provides TLS, again from the system.
if(WIN32)
  set(ADAPTERS_CNG ON CACHE BOOL "" FORCE)
  set(TWA_CIPHER talcite-cng)
else()
  set(TWA_CIPHER talcite-openssl)
endif()

add_subdirectory("${TALCITE_ADAPTERS_DIR}" talcite-adapters)

file(GLOB TWA_SOURCES CONFIGURE_DEPENDS "src/*.cpp")
file(GLOB TWA_HEADERS CONFIGURE_DEPENDS "src/include/twa/*.hpp")

add_library(twa-core STATIC ${TWA_SOURCES} ${TWA_HEADERS})

target_include_directories(twa-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/include")

# twa has no third_party directory of its own: JSON and XML come in through seams. twa-core links
# the nlohmann adapter PRIVATE, because a single place, `codecs.cpp`, chooses it and no public
# header knows it. The pugixml adapter is linked by whoever assembles the program or the tests,
# because `Nfo` takes the seam as a parameter.
target_link_libraries(twa-core PUBLIC talcite PRIVATE talcite-nlohmann)

# The program version is set once, in `project()`: the About window and the User-Agent of requests
# to the sources take it from here.
target_compile_definitions(twa-core PUBLIC TWA_VERSION="${PROJECT_VERSION}")

# The built-in values of the settings, defaults.json, made into the program by talcite's generator
# of settings (`tal_settings`): `settings::builtin()` gives them, and a handle with its type stands
# for each setting. The core lays them under the person's file.
add_library(twa-settings STATIC)
tal_settings(twa-settings defaults.json settings)
target_link_libraries(twa-core PUBLIC twa-settings)

# The texts of twa as C++ functions, one for each text of lang/en-US.json (talcite's `tal_texts`),
# with every other language checked against English at each build, so that a missing text, a lost
# {} or a missing plural form stops the build. Nothing links them yet: the core still reads its
# texts through `Lang`.
add_library(twa-texts STATIC)
tal_texts(twa-texts lang/en-US.json texts)

# The metadata sources live next to the core, not in it: the core knows only the seams (`Source`,
# `Fetcher`, `Vault` in `source.hpp`), and each source is a separate library, linked by whoever
# assembles the program or the tests, like the talcite adapters.
# The tools the sources share (the request queue, JSON reading) are also a library next to the core:
# the core does not need them, but every source that works over HTTP does.
add_library(twa-source-kit STATIC sources/kit/kit.cpp sources/kit/kit.hpp)

target_include_directories(twa-source-kit PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sources")

target_link_libraries(twa-source-kit PUBLIC twa-core)

add_library(twa-source-tmdb STATIC sources/tmdb/tmdb.cpp sources/tmdb/tmdb.hpp)

target_link_libraries(twa-source-tmdb PUBLIC twa-source-kit)

add_library(twa-source-tvmaze STATIC sources/tvmaze/tvmaze.cpp sources/tvmaze/tvmaze.hpp)

target_link_libraries(twa-source-tvmaze PUBLIC twa-source-kit)

add_library(twa-source-anilist STATIC sources/anilist/anilist.cpp sources/anilist/anilist.hpp)

target_link_libraries(twa-source-anilist PUBLIC twa-source-kit)

# The IMDb source reads a local base it builds from IMDb's data sets; the gzip of the data sets is
# unpacked through talcite's `UnpackProvider` seam, which whoever assembles the program supplies.
add_library(twa-source-imdb STATIC sources/imdb/imdb.cpp sources/imdb/imdb.hpp sources/imdb/base.cpp sources/imdb/base.hpp
            sources/imdb/build.cpp)

target_link_libraries(twa-source-imdb PUBLIC twa-source-kit)

add_library(twa-source-wikidata STATIC sources/wikidata/wikidata.cpp sources/wikidata/wikidata.hpp)

target_link_libraries(twa-source-wikidata PUBLIC twa-source-kit)

add_library(twa-source-musicbrainz STATIC sources/musicbrainz/musicbrainz.cpp sources/musicbrainz/musicbrainz.hpp)

target_link_libraries(twa-source-musicbrainz PUBLIC twa-source-kit)

add_library(twa-source-coverart STATIC sources/coverart/coverart.cpp sources/coverart/coverart.hpp)

target_link_libraries(twa-source-coverart PUBLIC twa-source-kit)

add_library(twa-source-listenbrainz STATIC sources/listenbrainz/listenbrainz.cpp sources/listenbrainz/listenbrainz.hpp)

target_link_libraries(twa-source-listenbrainz PUBLIC twa-source-kit)

add_library(twa-source-wikipedia STATIC sources/wikipedia/wikipedia.cpp sources/wikipedia/wikipedia.hpp)

target_link_libraries(twa-source-wikipedia PUBLIC twa-source-kit)

add_executable(twa app/twa.cpp)

# The sharing daemon: a separate program next to twa, which twa starts and leaves running on its own
# when there is work for it. Building twa builds it too, because twa looks for it in its own
# directory. pugixml reads the router description in UPnP IGD.
add_executable(twad app/twad.cpp)

target_link_libraries(twad PRIVATE twa-core talcite-pugixml ${TWA_CIPHER})

add_dependencies(twa twad)

# Contact in the User-Agent, which reads "twa/VERSION (CONTACT)": Wikimedia requires one from
# everyone who queries its API, limits requests without it the hardest and refuses them with 403
# or 429. Whoever builds the program may set a web or e-mail address of their own; left empty, the
# contact is the project's page, which names no person.
set(TWA_CONTACT "" CACHE STRING "Contact in the User-Agent of requests to metadata sources (web or e-mail address; empty: the project's page)")

set(twa_contact "${TWA_CONTACT}")

if(twa_contact STREQUAL "")
    set(twa_contact "https://github.com/hv6erT/twa")
endif()

target_compile_definitions(twa PRIVATE TWA_CONTACT="${twa_contact}")

# Windows manifest: paths longer than 260 characters without the `\\?\` prefix (`longPathAware`,
# when the system has LongPathsEnabled on), UTF-8 as the process's ANSI code page (`activeCodePage`,
# Windows 10 1903+), so that third-party libraries that open files through the narrow API, like
# stb, also get non-ASCII names right, and Windows 10/11 as the target system. MSVC merges the
# .manifest file by itself; MinGW gets it as a resource. The daemon gets the same manifest, since it
# also opens files with non-ASCII names.
if(WIN32)
  if(MSVC)
    target_sources(twa PRIVATE app/twa.manifest)
    target_sources(twad PRIVATE app/twa.manifest)
  else()
    enable_language(RC)
    target_sources(twa PRIVATE app/twa.rc)
    target_sources(twad PRIVATE app/twa.rc)
  endif()
endif()

# The program is linked with the adapters pugixml (NFO), tags (music tags), stb (images in F3) and
# TLS, and with the metadata sources; as above, whoever assembles the program supplies the seams.
target_link_libraries(twa PRIVATE twa-core twa-source-tmdb twa-source-tvmaze twa-source-anilist twa-source-imdb twa-source-wikidata
                      twa-source-musicbrainz twa-source-coverart twa-source-listenbrainz twa-source-wikipedia talcite-pugixml talcite-tags
                      talcite-stb talcite-miniz ${TWA_TLS})

# Languages, skins and images (the TMDB logo for the About window) are copied next to the
# executable on every build, and so is LICENSE, which the License button of the About window shows.
# The program looks for them there when the user's directory lacks them (the license only there and
# in share/doc/twa), so it runs from the build directory without any copying by hand.
add_custom_command(TARGET twa POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/lang"
          "$<TARGET_FILE_DIR:twa>/lang"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/skins"
          "$<TARGET_FILE_DIR:twa>/skins"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/images"
          "$<TARGET_FILE_DIR:twa>/images"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
          "$<TARGET_FILE_DIR:twa>/LICENSE"
  COMMENT "Copying lang/, skins/, images/ and LICENSE next to twa")

# Installation (`cmake --install`): the program goes to `bin/` and the data to `share/twa/`, where
# `paths::installed` looks for them relative to the program's directory, so an installation can be
# moved as a whole. The twa license (GPL 3.0 or later; `paths::documents` finds it there for the
# About window) and the licenses of the code that goes into the executable go with the program to
# `share/doc/twa/`: talcite and talcite-adapters, pugixml, nlohmann/json and miniz (all MIT),
# stb_image (MIT or public domain), and the Unicode license of the character tables generated from
# the Unicode Character Database. The skins taken from Midnight Commander carry their license in
# `skins/`. `skins/next`, the same skins converted for tal, is not installed: nothing reads it yet.
include(GNUInstallDirs)

install(TARGETS twa twad RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

install(DIRECTORY lang skins images DESTINATION "${CMAKE_INSTALL_DATADIR}/twa" REGEX "skins/next$" EXCLUDE)

install(FILES LICENSE NOTICES.md DESTINATION "${CMAKE_INSTALL_DOCDIR}")

install(FILES "${TALCITE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DOCDIR}/talcite")
install(FILES "${TALCITE_DIR}/LICENSE-UNICODE" DESTINATION "${CMAKE_INSTALL_DOCDIR}/unicode")

install(FILES "${TALCITE_ADAPTERS_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DOCDIR}/talcite-adapters")

install(FILES "${TALCITE_ADAPTERS_DIR}/pugixml/third_party/LICENSE.md"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}/pugixml")

install(FILES "${TALCITE_ADAPTERS_DIR}/nlohmann/third_party/LICENSE.MIT"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}/nlohmann")

install(FILES "${TALCITE_ADAPTERS_DIR}/miniz/third_party/LICENSE" DESTINATION "${CMAKE_INSTALL_DOCDIR}/miniz")

if(TWA_TESTS)
  enable_testing()
  add_subdirectory(test)
endif()
