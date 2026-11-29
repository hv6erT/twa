# twa 0.2, written anew on tal. tal comes from talcite, a git submodule in external/talcite pinned to
# the commit twa was tried with (or another checkout, TWA_TAL), built as a subdirectory without its
# trials and demos.
cmake_minimum_required(VERSION 3.21)

project(twa VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

if(NOT multi AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(TWA_TAL "${CMAKE_CURRENT_SOURCE_DIR}/external/talcite" CACHE PATH "The checkout of talcite that gives tal")
option(TWA_TESTS "Build the trials of twa (twa-test)" ON)
option(TWA_FUZZ "Build the fuzzers of twa (Clang with libFuzzer)" OFF)

if(NOT EXISTS "${TWA_TAL}/CMakeLists.txt")
  message(FATAL_ERROR "No talcite at TWA_TAL (\"${TWA_TAL}\"); run \"git submodule update --init\" or give the path of a checkout of talcite.")
endif()

set(TALCITE_TESTS OFF CACHE BOOL "" FORCE)
set(TALCITE_DEMOS OFF CACHE BOOL "" FORCE)
add_subdirectory("${TWA_TAL}" talcite EXCLUDE_FROM_ALL)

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
  src/arrangement.cpp
  src/browse.cpp
  src/card.cpp
  src/carried.cpp
  src/commands.cpp
  src/console.cpp
  src/folder.cpp
  src/evidence.cpp
  src/inquiry.cpp
  src/nfo.cpp
  src/item.cpp
  src/sources.cpp
  src/web.cpp
  src/following.cpp
  src/filter.cpp
  src/founding.cpp
  src/forms.cpp
  src/going.cpp
  src/shelving.cpp
  src/tidying.cpp
  src/gallery.cpp
  src/info.cpp
  src/iteminfo.cpp
  src/itemforms.cpp
  src/itemscreen.cpp
  src/incoming.cpp
  src/journal.cpp
  src/layouts.cpp
  src/library.cpp
  src/mainmenu.cpp
  src/skins.cpp
  src/tiles.cpp
  src/opening.cpp
  src/operations.cpp
  src/options.cpp
  src/pane.cpp
  src/photos.cpp
  src/preview.cpp
  src/documents.cpp
  src/queue.cpp
  src/screen.cpp
  src/shortcut.cpp
  src/speaking.cpp
  src/translations.cpp
  src/tree.cpp
  src/topbar.cpp
  src/view.cpp
  src/workspace.cpp)
target_include_directories(twa-core PUBLIC src)
twa_warned(twa-core)
target_link_libraries(twa-core PUBLIC tal-ui tal-net)
# The texts of twa in its languages (texts/*.json), made into twa::said and checked while it is
# built; the files travel inside the program (twa::languages), so nothing has to lie beside it.
tal_texts(twa-core texts/en-US.json twa::said)
tal_embedded(twa-core twa::languages texts/en-US.json texts/pl-PL.json)
# The skins twa carries (skins/*.json, made by tools/skins.py), inside the program as well
# (twa::skinfiles).
tal_embedded(twa-core twa::skinfiles skins/zmierzch.json skins/papier.json skins/default.json skins/dark.json skins/gotar.json
  skins/julia256.json skins/modarin256.json skins/nicedark.json skins/sand256.json skins/xoria256.json)
# The settings of twa: the built-in values (settings/defaults.json) made into twa::preset, the
# file of the person's keeping only what they changed.
tal_settings(twa-core settings/defaults.json twa::preset)
# The licences the card "About" shows whole: twa's (LICENSE) and tal's, from the checkout of
# talcite, under names of their own (twa::licences::twa, twa::licences::tal).
configure_file(LICENSE "${CMAKE_CURRENT_BINARY_DIR}/licences/twa.txt" COPYONLY)
configure_file("${TWA_TAL}/LICENSE" "${CMAKE_CURRENT_BINARY_DIR}/licences/tal.txt" COPYONLY)
tal_embedded(twa-core twa::licences "${CMAKE_CURRENT_BINARY_DIR}/licences/twa.txt" "${CMAKE_CURRENT_BINARY_DIR}/licences/tal.txt")
# The pictures twa carries (twa::pictures): the logo of TMDB the card "About" shows beside the words
# TMDB asks for, drawn from TMDB's own SVG at 240 pixels across.
tal_embedded(twa-core twa::pictures images/tmdb.png)
target_compile_definitions(twa-core PUBLIC TWA_VERSION="${PROJECT_VERSION}")
target_include_directories(twa-core PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/tal-embedded/twa-core")

add_executable(twa src/main.cpp)
target_link_libraries(twa PRIVATE twa-core)
twa_warned(twa)

# The probe of the keys a terminal lets through (tools/keys.cpp), a tool for development only.
add_executable(twa-keys tools/keys.cpp)
target_link_libraries(twa-keys PRIVATE tal-ui)
twa_warned(twa-keys)

if(TWA_TESTS)
  file(GLOB TWA_TEST_SOURCES CONFIGURE_DEPENDS "test/*.cpp")
  add_executable(twa-test ${TWA_TEST_SOURCES})
  target_link_libraries(twa-test PRIVATE twa-core tal-testing tal-scene)
  twa_warned(twa-test)
endif()

# The fuzzer of the reading of a layout (fuzz/arrangement.cpp), with libFuzzer.
if(TWA_FUZZ)
  add_executable(twa-arrangement-fuzz fuzz/arrangement.cpp)
  target_link_libraries(twa-arrangement-fuzz PRIVATE twa-core)
  target_compile_options(twa-arrangement-fuzz PRIVATE -fsanitize=fuzzer)
  target_link_options(twa-arrangement-fuzz PRIVATE -fsanitize=fuzzer)
endif()
