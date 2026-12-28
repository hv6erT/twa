# twa 1.0, written anew on tal. tal comes from talcite, a git submodule in external/talcite pinned to
# the commit twa was tried with (or another checkout, TWA_TAL), built as a subdirectory without its
# trials and demos.
cmake_minimum_required(VERSION 3.21)

# vcpkg on Windows, for libarchive (vcpkg.json): when nothing gave a toolchain, vcpkg's own is taken
# from VCPKG_ROOT, or else from the vcpkg on the PATH; its triplet is the static one of the compiler
# (x64-mingw-static for g++, else x64-windows-static, as the presets name them) unless one is given,
# and is read on Windows even without vcpkg (no warning of a preset's variable unused). So Visual
# Studio, which configures straight from CMakePresets.json, finds libarchive as scripts/build.cmake
# does. Nothing when TWA_LIBARCHIVE is off; it has to come before project(), which reads the
# toolchain.
if(CMAKE_HOST_WIN32 AND NOT CMAKE_TOOLCHAIN_FILE AND (NOT DEFINED TWA_LIBARCHIVE OR TWA_LIBARCHIVE))
  set(twa_vcpkg "")

  if(DEFINED ENV{VCPKG_ROOT})
    file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}" twa_vcpkg)
  else()
    find_program(TWA_VCPKG_PROGRAM vcpkg)

    if(TWA_VCPKG_PROGRAM)
      get_filename_component(twa_vcpkg "${TWA_VCPKG_PROGRAM}" DIRECTORY)
    endif()
  endif()

  if(twa_vcpkg AND EXISTS "${twa_vcpkg}/scripts/buildsystems/vcpkg.cmake")
    set(CMAKE_TOOLCHAIN_FILE "${twa_vcpkg}/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "vcpkg's toolchain, which gives libarchive")
  endif()
endif()

if(CMAKE_HOST_WIN32 AND NOT VCPKG_TARGET_TRIPLET)
  if(CMAKE_CXX_COMPILER MATCHES "g\\+\\+")
    set(VCPKG_TARGET_TRIPLET x64-mingw-static CACHE STRING "vcpkg's triplet")
  else()
    set(VCPKG_TARGET_TRIPLET x64-windows-static CACHE STRING "vcpkg's triplet")
  endif()
endif()

project(twa VERSION 1.0.0 LANGUAGES CXX)

if(WIN32)
  enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The runtime of C++ of MSVC linked in statically, as talcite links it: one runtime in the whole
# program (two would each keep their own heap, and what one gave the other could not take back),
# and twa.exe needs no redistributable of Visual C++ on the machine it runs on. The sources are
# UTF-8, as talcite's are (/utf-8): without it MSVC reads them in the code page of Windows, and a
# letter beyond ASCII in a literal of char32_t is several characters.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options(/utf-8)
endif()

get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

if(NOT multi AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(TWA_TAL "${CMAKE_CURRENT_SOURCE_DIR}/external/talcite" CACHE PATH "The checkout of talcite that gives tal")
option(TWA_TESTS "Build the trials of twa (twa-test-core, -ui, -films, -music)" ON)
option(TWA_FUZZ "Build the fuzzers of twa (Clang with libFuzzer)" OFF)
option(TWA_FPCALC "Download fpcalc of Chromaprint (AcoustID) and put it beside the program" ON)

if(NOT EXISTS "${TWA_TAL}/CMakeLists.txt")
  message(FATAL_ERROR "No talcite at TWA_TAL (\"${TWA_TAL}\"); run \"git submodule update --init\" or give the path of a checkout of talcite.")
endif()

set(TALCITE_TESTS OFF CACHE BOOL "" FORCE)
set(TALCITE_DEMOS OFF CACHE BOOL "" FORCE)
add_subdirectory("${TWA_TAL}" talcite EXCLUDE_FROM_ALL)

# Archives beyond tal's own zip, tar and tar.gz (7z, RAR, tar.xz, tar.bz2, tar.zst, passwords,
# packing) come through libarchive, by its adapter in talcite-adapters: a git submodule in
# external/talcite-adapters (or another checkout, TWA_ADAPTERS), built as a subdirectory with that
# adapter alone. libarchive is the system's on Linux (libarchive-dev); on Windows vcpkg builds it
# from vcpkg.json, statically (its toolchain taken at the top, or passed by scripts/build.cmake).
# Off, twa reads the archives tal reads and packs none.
option(TWA_LIBARCHIVE "Archives through libarchive (talcite-adapters)" ON)
set(TWA_ADAPTERS "${CMAKE_CURRENT_SOURCE_DIR}/external/talcite-adapters" CACHE PATH "The checkout of talcite-adapters that gives the adapter of libarchive")

if(TWA_LIBARCHIVE)
  if(NOT EXISTS "${TWA_ADAPTERS}/CMakeLists.txt")
    message(FATAL_ERROR "No talcite-adapters at TWA_ADAPTERS (\"${TWA_ADAPTERS}\"); run \"git submodule update --init\", give the path of a checkout, or build without archives through libarchive (-DTWA_LIBARCHIVE=OFF).")
  endif()

  find_package(LibArchive 3.4)

  if(NOT LibArchive_FOUND)
    message(FATAL_ERROR "No libarchive 3.4 or later: install libarchive-dev on Linux; on Windows set VCPKG_ROOT or put vcpkg on the PATH (twa takes its toolchain from either), or give CMAKE_TOOLCHAIN_FILE; or build without archives through libarchive (-DTWA_LIBARCHIVE=OFF).")
  endif()

  set(TALCITE_DIR "${TWA_TAL}" CACHE PATH "" FORCE)
  set(ADAPTERS_LIBARCHIVE ON CACHE BOOL "" FORCE)
  set(ADAPTERS_TESTS OFF CACHE BOOL "" FORCE)
  set(ADAPTERS_CHECKS OFF CACHE BOOL "" FORCE)
  add_subdirectory("${TWA_ADAPTERS}" talcite-adapters EXCLUDE_FROM_ALL)
endif()

# A release (TWA_RELEASE, which the scripts of building set for a package) is built for use: with
# none of the switches of tal that weaken security or keep secrets anew (each off unless the
# programmer turns it on), as an option of tal or as a definition among the flags of the compiler.
option(TWA_RELEASE "A build of a release, refusing what weakens security" OFF)

if(TWA_RELEASE)
  set(twa_unsafe "")

  foreach(one TAL_OWN_SUMS TAL_WEAK_SUMS TAL_OWN_CURVE TAL_REMEMBER_LOGINS TAL_SECRETS_FILE)
    if(${one} OR "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE} ${CMAKE_CXX_FLAGS_DEBUG}" MATCHES "-D${one}([ =]|$)")
      list(APPEND twa_unsafe ${one})
    endif()
  endforeach()

  if(twa_unsafe)
    message(FATAL_ERROR "A release is not built with ${twa_unsafe}: they weaken security; turn them off, or build without TWA_RELEASE.")
  endif()

  if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    message(FATAL_ERROR "A release is built as Release, not ${CMAKE_BUILD_TYPE}.")
  endif()
endif()

# The warnings asked of twa's own code (not of tal's): all the usual ones, as errors with
# TWA_WERROR.
option(TWA_WERROR "Make the warnings of twa's own code errors" OFF)

function(twa_warned target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 $<$<BOOL:${TWA_WERROR}>:/WX>)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion $<$<BOOL:${TWA_WERROR}>:-Werror>)
  endif()
endfunction()

# Everything of twa but its main: what the program and its trials share.
add_library(twa-core STATIC
  src/about.cpp
  src/alternate.cpp
  src/archiving.cpp
  src/arrangement.cpp
  src/bin.cpp
  src/brainz.cpp
  src/browse.cpp
  src/card.cpp
  src/carried.cpp
  src/checks.cpp
  src/chips.cpp
  src/codepages.cpp
  src/commands.cpp
  src/console.cpp
  src/decisions.cpp
  src/folder.cpp
  src/foldercomparison.cpp
  src/folderparts.cpp
  src/computer.cpp
  src/countrynames.cpp
  src/folderreach.cpp
  src/folderrows.cpp
  src/foldershelf.cpp
  src/folderview.cpp
  src/habits.cpp
  src/evidence.cpp
  src/exchanging.cpp
  src/inquiry.cpp
  src/nfo.cpp
  src/item.cpp
  src/backedfiles.cpp
  src/trashledger.cpp
  src/contents.cpp
  src/soundtags.cpp
  src/sources.cpp
  src/web.cpp
  src/following.cpp
  src/fileactions.cpp
  src/facts.cpp
  src/filter.cpp
  src/renameline.cpp
  src/renaming.cpp
  src/sending.cpp
  src/founding.cpp
  src/forms.cpp
  src/lockform.cpp
  src/segments.cpp
  src/going.cpp
  src/shelving.cpp
  src/tidying.cpp
  src/altering.cpp
  src/stepping.cpp
  src/imdb.cpp
  src/imdbsource.cpp
  src/leftover.cpp
  src/links.cpp
  src/info.cpp
  src/languagenames.cpp
  src/editions.cpp
  src/edits.cpp
  src/episodes.cpp
  src/mediasaid.cpp
  src/origin.cpp
  src/properties.cpp
  src/sheet.cpp
  src/sieve.cpp
  src/compare.cpp
  src/itemforms.cpp
  src/kinds.cpp
  src/moments.cpp
  src/naming.cpp
  src/synctext.cpp
  src/systemtrash.cpp
  src/visits.cpp
  src/itemscreen.cpp
  src/incoming.cpp
  src/gate.cpp
  src/intake.cpp
  src/intakeform.cpp
  src/itempane.cpp
  src/music.cpp
  src/books.cpp
  src/bookcard.cpp
  src/bookintake.cpp
  src/bookshelf.cpp
  src/booktags.cpp
  src/epubs.cpp
  src/booksources.cpp
  src/comicintake.cpp
  src/comiccard.cpp
  src/comicfiles.cpp
  src/comiceditions.cpp
  src/comics.cpp
  src/comicsources.cpp
  src/marc.cpp
  src/comicshelf.cpp
  src/playlists.cpp
  src/albums.cpp
  src/hearing.cpp
  src/discid.cpp
  src/albumsaid.cpp
  src/album.cpp
  src/history.cpp
  src/historycard.cpp
  src/measured.cpp
  src/prints.cpp
  src/seen.cpp
  src/journal.cpp
  src/logfile.cpp
  src/librarydesk.cpp
  src/lookups.cpp
  src/library.cpp
  src/mainmenu.cpp
  src/skins.cpp
  src/tiles.cpp
  src/opening.cpp
  src/operations.cpp
  src/options.cpp
  src/optionsview.cpp
  src/optionsheet.cpp
  src/viewport.cpp
  src/panewords.cpp
  src/photos.cpp
  src/memories.cpp
  src/memoryplaces.cpp
  src/memoryintake.cpp
  src/memoryform.cpp
  src/suggestions.cpp
  src/quality.cpp
  src/musicsound.cpp
  src/spectrum.cpp
  src/albumgaps.cpp
  src/preview.cpp
  src/documents.cpp
  src/queue.cpp
  src/report.cpp
  src/recall.cpp
  src/reviewreading.cpp
  src/screen.cpp
  src/seeking.cpp
  src/seeksections.cpp
  src/screenoptions.cpp
  src/screenpart.cpp
  src/sharelogins.cpp
  src/archivelocks.cpp
  src/shortcut.cpp
  src/speaking.cpp
  src/spinner.cpp
  src/translations.cpp
  src/tree.cpp
  src/vetting.cpp
  src/weighing.cpp
  src/workspace.cpp
  src/workspace/bin.cpp
  src/workspace/card.cpp
  src/workspace/carriage.cpp
  src/workspace/gallery.cpp
  src/workspace/layouts.cpp
  src/workspace/layoutsbar.cpp
  src/workspace/pane.cpp
  src/workspace/saving.cpp
  src/workspace/view.cpp
  src/workspace/workspace.cpp)
target_include_directories(twa-core PUBLIC src)
twa_warned(twa-core)
target_link_libraries(twa-core PUBLIC tal-ui tal-net tal-media)

if(TWA_LIBARCHIVE)
  target_link_libraries(twa-core PUBLIC tal-libarchive)
  target_compile_definitions(twa-core PUBLIC TWA_LIBARCHIVE)
endif()
# The texts of twa in its languages (texts/*.json), made into twa::said and checked while it is
# built; the files travel inside the program (twa::languages), so nothing has to lie beside it.
tal_texts(twa-core texts/en-US.json twa::said)
tal_embedded(twa-core twa::languages texts/en-US.json texts/pl-PL.json)
# The skins twa carries (skins/*.json, kept alike by tools/skins.py), inside the program as well
# (twa::skinfiles).
tal_embedded(twa-core twa::skinfiles skins/zmierzch.json skins/papier.json skins/default.json skins/dark.json skins/gotar.json
  skins/julia256.json skins/modarin256.json skins/nicedark.json skins/sand256.json skins/xoria256.json)
# The settings of twa: the built-in values (settings/defaults.json) made into twa::preset, the
# file of the person's keeping only what they changed.
tal_settings(twa-core settings/defaults.json twa::preset)
# The licences the card "About" shows whole: twa's (LICENSE) and tal's, from the checkout of
# talcite, under names of their own (twa::licences::twa, twa::licences::tal); with the renderer of
# PDF (tal-render-pdfium) also those of PDFium and of what it holds, as tal joined them
# (twa::licences::pdfium, and TWA_PDFIUM tells the card so).
configure_file(LICENSE "${CMAKE_CURRENT_BINARY_DIR}/licences/twa.txt" COPYONLY)
configure_file("${TWA_TAL}/LICENSE" "${CMAKE_CURRENT_BINARY_DIR}/licences/tal.txt" COPYONLY)
set(twa_licences "${CMAKE_CURRENT_BINARY_DIR}/licences/twa.txt" "${CMAKE_CURRENT_BINARY_DIR}/licences/tal.txt")

if(TARGET tal-render-pdfium)
  get_target_property(twa_pdfium_built tal-render-pdfium BINARY_DIR)
  configure_file("${twa_pdfium_built}/pdfium-licenses/licenses.txt" "${CMAKE_CURRENT_BINARY_DIR}/licences/pdfium.txt" COPYONLY)
  list(APPEND twa_licences "${CMAKE_CURRENT_BINARY_DIR}/licences/pdfium.txt")
  target_compile_definitions(twa-core PRIVATE TWA_PDFIUM)
endif()

# The licences of Chromaprint and of FFmpeg, which fpcalc holds (packaging/licences), when the
# checkout has them: the card shows them when fpcalc lies beside the program (TWA_HEARING tells it
# that they are built in).
set(twa_hearing_licences "${CMAKE_CURRENT_SOURCE_DIR}/packaging/licences/chromaprint.txt" "${CMAKE_CURRENT_SOURCE_DIR}/packaging/licences/ffmpeg.txt")
set(twa_hearing_licensed ON)

foreach(one IN LISTS twa_hearing_licences)
  if(NOT EXISTS "${one}")
    set(twa_hearing_licensed OFF)
  endif()
endforeach()

if(twa_hearing_licensed)
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/packaging/licences/chromaprint.txt" "${CMAKE_CURRENT_BINARY_DIR}/licences/chromaprint.txt" COPYONLY)
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/packaging/licences/ffmpeg.txt" "${CMAKE_CURRENT_BINARY_DIR}/licences/ffmpeg.txt" COPYONLY)
  list(APPEND twa_licences "${CMAKE_CURRENT_BINARY_DIR}/licences/chromaprint.txt" "${CMAKE_CURRENT_BINARY_DIR}/licences/ffmpeg.txt")
  target_compile_definitions(twa-core PRIVATE TWA_HEARING)
endif()

# The licences of libarchive and of the libraries it is built with (zlib, bzip2, liblzma, zstd),
# when twa reads archives through it (twa::licences::libarchive): the copyrights vcpkg installed
# with them where vcpkg built them (Windows, linked in), else the texts of packaging/licences.
if(TWA_LIBARCHIVE)
  set(twa_archives_licence "${CMAKE_CURRENT_BINARY_DIR}/licences/libarchive.txt")
  set(twa_vcpkg_shared "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")

  if(VCPKG_INSTALLED_DIR AND EXISTS "${twa_vcpkg_shared}/libarchive/copyright")
    set(twa_archives_text "The licences of libarchive and of the libraries it is built with in twa.\n")

    foreach(port IN ITEMS libarchive zlib bzip2 liblzma zstd)
      if(EXISTS "${twa_vcpkg_shared}/${port}/copyright")
        file(READ "${twa_vcpkg_shared}/${port}/copyright" twa_port_text)
        string(APPEND twa_archives_text "\n========================================================================\n${port}\n========================================================================\n\n${twa_port_text}")
      endif()
    endforeach()

    file(WRITE "${twa_archives_licence}" "${twa_archives_text}")
  else()
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/packaging/licences/libarchive.txt" "${twa_archives_licence}" COPYONLY)
  endif()

  list(APPEND twa_licences "${twa_archives_licence}")
endif()

tal_embedded(twa-core twa::licences ${twa_licences})
# The pictures twa carries (twa::pictures): the logo of TMDB the card "About" shows beside the words
# TMDB asks for, drawn from TMDB's own SVG at 240 pixels across, and twa's own icon at its head.
tal_embedded(twa-core twa::pictures images/tmdb.png images/twa.png)
# The tables twa reads its knowledge from (twa::tables): the tails services add to the names of
# the recordings they give (tables/tails.json), which a title read from a file name goes without;
# the languages of tracks with their codes and names (tables/languages.json); the tags of releases
# a title read from a name goes without, the editions among them (tables/tags.json); the countries
# of releases with their names (tables/countries.json).
tal_embedded(twa-core twa::tables tables/tails.json tables/languages.json tables/tags.json tables/countries.json)
# The version twa says: TWA_VERSION_TEXT when given, else the version of the project alone when it
# is built from a clean tree on its tag ("1.0.0" on v1.0.0), else with the commit of git it was
# built from ("1.0.0+1f1d6dc", "-dirty" with changes not committed), else the version alone.
set(TWA_VERSION_TEXT "" CACHE STRING "The version twa says; empty for the project's, with the commit of git off its tag")

if(TWA_VERSION_TEXT)
  set(twa_version "${TWA_VERSION_TEXT}")
else()
  set(twa_version "${PROJECT_VERSION}")
  find_package(Git QUIET)

  if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(COMMAND "${GIT_EXECUTABLE}" describe --always --dirty --abbrev=7 --exclude=*
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE twa_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" describe --tags --exact-match --dirty --match "v${PROJECT_VERSION}"
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE twa_tag OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)

    if(twa_tag STREQUAL "v${PROJECT_VERSION}")
      set(twa_version "${PROJECT_VERSION}")
    elseif(twa_commit)
      set(twa_version "${PROJECT_VERSION}+${twa_commit}")
    endif()
  endif()
endif()

message(STATUS "twa ${twa_version}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/version.txt" "${twa_version}")
target_compile_definitions(twa-core PUBLIC TWA_VERSION="${twa_version}")
target_include_directories(twa-core PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/tal-embedded/twa-core")

add_executable(twa src/main.cpp)
target_link_libraries(twa PRIVATE twa-core)
twa_warned(twa)

# A diagnosis, off unless asked for: once the loop has not answered for 5 s, the stacks of the
# program go to stalls.txt in twa's folder of settings (tal::StallWatch), to find what holds twa
# still on someone's computer.
option(TWA_STALL_DUMP "Stacks of a program standing still written to stalls.txt" OFF)

if(TWA_STALL_DUMP)
  target_compile_definitions(twa PRIVATE TWA_STALL_DUMP)
endif()

# The renderer of PDF (tal-render-pdfium, with TAL_PDFIUM) is built with the program, which looks
# for it beside itself; talcite's targets are otherwise built only when something needs them.
if(TARGET tal-render-pdfium)
  add_dependencies(twa tal-render-pdfium)
endif()

# The helper with the rights of an administrator (tal-elevated) is built with the program, which
# starts it from beside itself when a change needs those rights ("As administrator").
add_dependencies(twa tal-elevated)

# A release for Linux carries the C++ library of GCC inside (as the one of Windows does), so that it
# needs of the system only its C library (glibc 2.38 or later), OpenSSL 3 and libarchive.
if(TWA_RELEASE AND NOT WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_link_options(twa PRIVATE -static-libstdc++ -static-libgcc)

  target_link_options(tal-elevated PRIVATE -static-libstdc++ -static-libgcc)

  if(TARGET tal-render-pdfium)
    target_link_options(tal-render-pdfium PRIVATE -static-libstdc++ -static-libgcc)
  endif()
endif()

# On Windows the program carries its icon (images/twa.ico) and its version where Explorer shows
# them (src/twa.rc.in).
if(WIN32)
  set(TWA_ICON "${CMAKE_CURRENT_SOURCE_DIR}/images/twa.ico")
  string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" twa_numbers "${PROJECT_VERSION}")
  string(REPLACE "." "," TWA_VERSION_COMMAS "${twa_numbers},0")
  set(TWA_VERSION_SAID "${twa_version}")
  configure_file(src/twa.rc.in "${CMAKE_CURRENT_BINARY_DIR}/twa.rc" @ONLY)
  target_sources(twa PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/twa.rc")
endif()

# What a package holds (cpack): the program, its licence, the licence of tal and, with PDFium, the
# licences of PDFium and of what it holds; the READMEs and the guides in English and Polish;
# elsewhere than on Windows also its entry for the menus of the desktop and its icon. A zip on
# Windows, a tarball elsewhere, named after the version and the system (cmake/package.cmake, which
# scripts/build.cmake runs after it, adds the sums, the installer of Windows and the AppImage).
include(GNUInstallDirs)

set(twa_documents README.md README.pl.md docs/GUIDE.md docs/PRZEWODNIK.md)

if(WIN32)
  set(twa_bin .)
  set(twa_doc .)
else()
  set(twa_bin "${CMAKE_INSTALL_BINDIR}")
  set(twa_doc "${CMAKE_INSTALL_DOCDIR}")
endif()

install(TARGETS twa RUNTIME DESTINATION "${twa_bin}")
install(FILES LICENSE ${twa_documents} DESTINATION "${twa_doc}")
install(FILES "${TWA_TAL}/LICENSE" DESTINATION "${twa_doc}/licences" RENAME tal.txt)

if(TWA_LIBARCHIVE)
  install(FILES "${twa_archives_licence}" DESTINATION "${twa_doc}/licences")
endif()

# The helper with the rights of an administrator goes beside the program, which starts it from
# there.
install(TARGETS tal-elevated RUNTIME DESTINATION "${twa_bin}")

# The renderer of PDF (tal-render-pdfium, with TAL_PDFIUM) goes beside the program, which looks for
# it there; on Windows it carries PDFium inside, elsewhere the library lies beside it. The
# licences of PDFium go as one text, as tal joined them.
if(TARGET tal-render-pdfium)
  get_target_property(twa_tal_built tal-render-pdfium BINARY_DIR)
  install(TARGETS tal-render-pdfium RUNTIME DESTINATION "${twa_bin}")
  install(FILES "${twa_tal_built}/pdfium-licenses/licenses.txt" DESTINATION "${twa_doc}/licences" RENAME pdfium.txt)

  if(NOT WIN32)
    install(FILES "$<TARGET_FILE_DIR:tal-render-pdfium>/libpdfium.so" DESTINATION "${CMAKE_INSTALL_BINDIR}" OPTIONAL)
  endif()
endif()

# fpcalc of Chromaprint 1.5.1 (TWA_FPCALC, on by default), which AcoustID wants the fingerprints
# of, downloaded once from the releases of Chromaprint and checked by its SHA-256, goes beside the
# program in the build and in the package, with the licences of Chromaprint and of FFmpeg it
# holds; twa runs it only from there, never from PATH. A checkout without the licences refuses it;
# a build for another system than Linux x86-64 or Windows x64 goes on without it, saying so, and
# twa then says in its options that fpcalc is missing.
if(TWA_FPCALC AND NOT ((WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8) OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")))
  message(WARNING "TWA_FPCALC has no fpcalc for ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}; twa is built without it.")
  set(TWA_FPCALC OFF)
endif()

if(TWA_FPCALC)
  if(NOT twa_hearing_licensed)
    message(FATAL_ERROR "TWA_FPCALC wants the licences of Chromaprint and of FFmpeg in packaging/licences (chromaprint.txt, ffmpeg.txt).")
  endif()

  set(twa_fpcalc_site "https://github.com/acoustid/chromaprint/releases/download/v1.5.1")

  if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(twa_fpcalc_archive "chromaprint-fpcalc-1.5.1-windows-x86_64.zip")
    set(twa_fpcalc_sum "36b478e16aa69f757f376645db0d436073a42c0097b6bb2677109e7835b59bbc")
    set(twa_fpcalc_name "fpcalc.exe")
  else()
    set(twa_fpcalc_archive "chromaprint-fpcalc-1.5.1-linux-x86_64.tar.gz")
    set(twa_fpcalc_sum "4d7433a7f778e5946d7225230681cbcd634e153316ecac87c538c33ac32387a5")
    set(twa_fpcalc_name "fpcalc")
  endif()

  set(twa_fpcalc_got "${CMAKE_CURRENT_BINARY_DIR}/fpcalc/${twa_fpcalc_archive}")

  if(NOT EXISTS "${twa_fpcalc_got}")
    file(DOWNLOAD "${twa_fpcalc_site}/${twa_fpcalc_archive}" "${twa_fpcalc_got}" EXPECTED_HASH SHA256=${twa_fpcalc_sum} TLS_VERIFY ON STATUS twa_fpcalc_status)
    list(GET twa_fpcalc_status 0 twa_fpcalc_code)

    if(NOT twa_fpcalc_code EQUAL 0)
      file(REMOVE "${twa_fpcalc_got}")
      message(FATAL_ERROR "fpcalc was not downloaded: ${twa_fpcalc_status}")
    endif()
  endif()

  file(ARCHIVE_EXTRACT INPUT "${twa_fpcalc_got}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/fpcalc/extracted")
  file(GLOB_RECURSE twa_fpcalc_found "${CMAKE_CURRENT_BINARY_DIR}/fpcalc/extracted/*/${twa_fpcalc_name}")

  if(NOT twa_fpcalc_found)
    message(FATAL_ERROR "No ${twa_fpcalc_name} in ${twa_fpcalc_archive}.")
  endif()

  list(GET twa_fpcalc_found 0 twa_fpcalc)
  add_custom_command(TARGET twa POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${twa_fpcalc}" "$<TARGET_FILE_DIR:twa>/${twa_fpcalc_name}" VERBATIM)
  install(PROGRAMS "${twa_fpcalc}" DESTINATION "${twa_bin}")
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/licences/chromaprint.txt" "${CMAKE_CURRENT_SOURCE_DIR}/packaging/licences/ffmpeg.txt" DESTINATION "${twa_doc}/licences")
endif()

if(WIN32)
  install(FILES images/twa.ico DESTINATION .)
  set(CPACK_GENERATOR ZIP)
else()
  install(FILES packaging/twa.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
  install(FILES images/twa.png DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps")
  install(FILES images/twa.svg DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
  set(CPACK_GENERATOR TGZ)
endif()

string(TOLOWER "${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}" twa_system)
set(CPACK_PACKAGE_NAME twa)
set(CPACK_PACKAGE_VERSION "${twa_version}")
set(CPACK_PACKAGE_FILE_NAME "twa-${twa_version}-${twa_system}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "A file manager and a keeper of media libraries for the terminal")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_STRIP_FILES ON)
include(CPack)

# The probe of the keys a terminal lets through (tools/keys.cpp), a tool for development only.
add_executable(twa-keys tools/keys.cpp)
target_link_libraries(twa-keys PRIVATE tal-ui)
twa_warned(twa-keys)

# The measure of a folder of a library (tools/measure.cpp): how long its list and its recognition
# from the disk take, reading only; a tool for development, outside the release.
add_executable(twa-measure tools/measure.cpp)
target_link_libraries(twa-measure PRIVATE twa-core)
twa_warned(twa-measure)

# The corpus of names (tools/names.cpp): what twa reads from the names of a list of paths, or how
# that differs from a table made before; a tool for development, outside the release.
add_executable(twa-names tools/names.cpp)
target_link_libraries(twa-names PRIVATE twa-core)
twa_warned(twa-names)

if(TWA_TESTS)
  # What the trials share (test/common/): the desk they work on, the runner's main, and the files
  # they carry, compiled once for every program of trials.
  add_library(twa-trials OBJECT test/common/desk.cpp test/common/main.cpp test/common/samples.cpp)
  target_include_directories(twa-trials PUBLIC test/common "${CMAKE_CURRENT_BINARY_DIR}/tal-embedded/twa-trials")
  target_link_libraries(twa-trials PUBLIC twa-core tal-testing tal-scene)
  twa_warned(twa-trials)
  # Sounds that ffmpeg made, from the trials of tal, for checking files whole and for their spectra.
  tal_embedded(twa-trials twa::sounds "${TWA_TAL}/tal/test/sounds/stereo.flac" "${TWA_TAL}/tal/test/sounds/tone.flac" "${TWA_TAL}/tal/test/sounds/vbr.mp3"
    "${TWA_TAL}/tal/test/sounds/band.flac" "${TWA_TAL}/tal/test/sounds/lossy.flac" "${TWA_TAL}/tal/test/sounds/upsampled.flac")
  # Media that ffmpeg made (the Dolby Vision configuration put in by hand), and what MediaInfo 24.01
  # says of them, for the full report.
  tal_embedded(twa-trials twa::media test/media/matroska.mkv test/media/mpeg4.mp4 test/media/jpeg.jpg test/media/flac.flac test/media/mpeg_audio.mp3 test/media/dolby_vision.mp4
               test/media/hdr10.mkv test/media/mbaff.mp4 test/media/baseline.mkv)
  tal_embedded(twa-trials twa::mediainfo test/mediainfo/matroska_text.txt test/mediainfo/matroska_json.json test/mediainfo/mpeg4_text.txt test/mediainfo/mpeg4_json.json
               test/mediainfo/jpeg_text.txt test/mediainfo/jpeg_json.json test/mediainfo/flac_text.txt test/mediainfo/flac_json.json test/mediainfo/mpeg_audio_text.txt
               test/mediainfo/mpeg_audio_json.json test/mediainfo/dolby_vision_text.txt test/mediainfo/dolby_vision_json.json
               test/mediainfo/hdr10_text.txt test/mediainfo/hdr10_json.json test/mediainfo/mbaff_text.txt test/mediainfo/mbaff_json.json test/mediainfo/baseline_text.txt
               test/mediainfo/baseline_json.json)

  # The trials run by CTest (and so by the test presets and the IDEs), from the sources: a program
  # for each area, so that each is built and run on its own (ctest -R <area>) and the areas run
  # side by side. On Linux also the script of building said dry: a package for Windows with PDFium
  # from an archive (the generators of tal first, every switch said, the packages made), a strict
  # debugging build with its trials, and a word it does not know refused.
  enable_testing()

  # The trials of `area`: the program twa-test-<area> of the files in test/<area>/, and a test of
  # CTest named after the area.
  function(twa_trials area)
    file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test/${area}/*.cpp")
    add_executable(twa-test-${area} ${sources})
    target_link_libraries(twa-test-${area} PRIVATE twa-trials)
    twa_warned(twa-test-${area})
    add_test(NAME ${area} COMMAND twa-test-${area} WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  endfunction()

  # core: what files and the sources say, names, the sieve, the queue and the journal, without the
  # screen; ui: the screen, folder cards, windows and properties; films: libraries of films, coming
  # in, review, suggestions, tidying; music: libraries of music and of memories.
  twa_trials(core)
  twa_trials(ui)
  twa_trials(films)
  twa_trials(music)

  if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(twa_script "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build.cmake")

    add_test(NAME build-script-windows COMMAND "${CMAKE_COMMAND}" -P "${twa_script}" dry windows package pdfium "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" tal "${TWA_TAL}" jobs 3)
    set_tests_properties(build-script-windows PROPERTIES
      PASS_REGULAR_EXPRESSION "-B [^\n]*/build/host [^\n]*-DTALCITE_TESTS=OFF.*--target tal-texts tal-settings --parallel 3.*--preset cross-windows-package -DTWA_TESTS=OFF -DTWA_WERROR=OFF -DTAL_PDFIUM=ON -DTAL_PDFIUM_ARCHIVE=[^\n]*/LICENSE.*--build --preset cross-windows-package --parallel 3.*cpack --preset cross-windows-package.*-DDIST=[^\n]*/dist [^\n]*package\\.cmake")
    add_test(NAME build-script-debug COMMAND "${CMAKE_COMMAND}" -P "${twa_script}" dry debug strict tests tal "${TWA_TAL}")
    set_tests_properties(build-script-debug PROPERTIES PASS_REGULAR_EXPRESSION "--preset linux-debug -DTWA_TESTS=ON -DTWA_WERROR=ON -DTAL_PDFIUM=OFF.*--build --preset linux-debug.*ctest --preset linux-debug")
    add_test(NAME build-script-unknown COMMAND "${CMAKE_COMMAND}" -P "${twa_script}" dry bogus)
    set_tests_properties(build-script-unknown PROPERTIES WILL_FAIL TRUE)
  endif()

  # Every skin has the rules of zmierzch (tools/skins.py), where there is a Python to tell.
  find_package(Python3 3.10 QUIET COMPONENTS Interpreter)

  if(Python3_Interpreter_FOUND)
    add_test(NAME skins COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/skins.py" --check)
  endif()
endif()

# The fuzzer of the reading of a layout (fuzz/arrangement.cpp), with libFuzzer.
if(TWA_FUZZ)
  add_executable(twa-arrangement-fuzz fuzz/arrangement.cpp)
  target_link_libraries(twa-arrangement-fuzz PRIVATE twa-core)
  target_compile_options(twa-arrangement-fuzz PRIVATE -fsanitize=fuzzer)
  target_link_options(twa-arrangement-fuzz PRIVATE -fsanitize=fuzzer)
endif()
