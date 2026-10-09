file(GLOB TWA_TEST_SOURCES CONFIGURE_DEPENDS "*.cpp")

add_executable(twa-test ${TWA_TEST_SOURCES})

# Próby stoją w osobnym katalogu, nie obok `twa`: tam CMake kładzie `lang/` i `skins/`, a próby
# same rozstrzygają, co leży obok programu — wykaz języków czy skórek ma być taki, jaki próba
# postawiła, a nie taki, jaki akurat dołączono.
set_target_properties(twa-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")

foreach(chosen IN LISTS CMAKE_CONFIGURATION_TYPES)
  string(TOUPPER "${chosen}" loud)
  set_target_properties(twa-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${loud} "${CMAKE_BINARY_DIR}/test")
endforeach()

# Prywatne nagłówki twa są tu widoczne celowo: rozbiór adresów na bliskie i dalekie (`presence.hpp`)
# sprawdza się na adresach ułożonych w próbie, bo prawdziwe karty sieciowe maszyny prób są byle jakie.
target_include_directories(twa-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/src")

# Próby NFO i ustawień chodzą na prawdziwych przejściówkach pugixml i nlohmann — twa nie jest
# talcite i atrapy parsera nie potrzebuje; szew sprawdza się u siebie, tam gdzie powstał. Próba
# `Store` sprawdza za to wprost pliki: ścieżki, sprzątanie pustych gałęzi, zapis przez
# przemianowanie — inaczej sprawdzałyby się dopiero przez `Settings`.
target_link_libraries(twa-test PRIVATE twa-core twa-source-tmdb twa-source-tvmaze twa-source-wikidata twa-source-musicbrainz twa-source-coverart twa-source-listenbrainz twa-source-wikipedia talcite-pugixml talcite-nlohmann talcite-stb talcite-tags ${TWA_CIPHER})

# Próba nazw sprawdza także nazwy z talcite, więc musi wiedzieć, gdzie biblioteka leży. Gdy
# talcite wejdzie do `third_party`, zmieni się tu jedna ścieżka i nic poza nią.
target_compile_definitions(twa-test PRIVATE TWA_TALCITE_DIR="${TALCITE_DIR}")

add_test(NAME twa COMMAND twa-test)

# Próba demona budzi prawdziwy program `twad` i musi wiedzieć, gdzie go zbudowano.
add_dependencies(twa-test twad)

target_compile_definitions(twa-test PRIVATE TWA_DAEMON="$<TARGET_FILE:twad>")
