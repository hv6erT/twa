file(GLOB TWA_TEST_SOURCES CONFIGURE_DEPENDS "*.cpp")

# The runner is tal::testing's, with the programs every suite pretends to be.
add_executable(twa-test ${TWA_TEST_SOURCES} "${TALCITE_DIR}/tal/test/pretending.cpp")

# The tests sit in a separate directory, not next to `twa`: CMake puts `lang/` and `skins/` there,
# and the tests decide for themselves what lies next to the program, so the list of languages or
# skins is the one a test set up, not whatever happened to be copied in.
set_target_properties(twa-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")

foreach(chosen IN LISTS CMAKE_CONFIGURATION_TYPES)
  string(TOUPPER "${chosen}" loud)
  set_target_properties(twa-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${loud} "${CMAKE_BINARY_DIR}/test")
endforeach()

# The private headers of twa are visible here on purpose: the split of addresses into near and far
# (`presence.hpp`) is tested on addresses the test lays out, because the real network adapters of
# the test machine are whatever they happen to be.
target_include_directories(twa-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/src")

# The NFO and settings tests run on the real pugixml and nlohmann adapters: twa is not talcite and
# needs no fake parser, as the seam itself is tested in talcite, where it is defined. The `Store`
# tests, on the other hand, check the files directly: paths, removal of empty branches, writing
# through a rename. Otherwise those would be checked only through `Settings`.
target_link_libraries(twa-test PRIVATE twa-core twa-source-tmdb twa-source-tvmaze twa-source-anilist twa-source-imdb twa-source-wikidata twa-source-musicbrainz twa-source-coverart twa-source-listenbrainz twa-source-wikipedia talcite-pugixml talcite-nlohmann talcite-stb talcite-tags talcite-miniz ${TWA_CIPHER})

target_link_libraries(twa-test PRIVATE tal-testing tal-ui)

# The naming test also checks names from talcite, so it has to know where the library lies. If
# talcite moves into a third_party directory, this one path changes and nothing else.
target_compile_definitions(twa-test PRIVATE TWA_TALCITE_DIR="${TALCITE_DIR}")

# The sketching trials compare the files in docs/ui with the interfaces the code builds; the files
# stay in the sources and never go to the user's computer.
target_compile_definitions(twa-test PRIVATE TWA_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

add_test(NAME twa COMMAND twa-test)

# The daemon test starts the real program `twad` and has to know where it was built.
add_dependencies(twa-test twad)

target_compile_definitions(twa-test PRIVATE TWA_DAEMON="$<TARGET_FILE:twad>")
