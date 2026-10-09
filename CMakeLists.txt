# 3.21: `PROJECT_IS_TOP_LEVEL` i polityki do tej wersji włącznie — w tym CMP0091, czyli wybór
# biblioteki uruchomieniowej MSVC przez CMAKE_MSVC_RUNTIME_LIBRARY. Visual Studio 2022 ma nowszy.
cmake_minimum_required(VERSION 3.21)

if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)

  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
      "$<$<CONFIG:Debug>:EditAndContinue>$<$<CONFIG:RelWithDebInfo>:ProgramDatabase>")
endif()

project(twa VERSION 0.1.0 LANGUAGES CXX)

# Generator jednokonfiguracyjny (Make, Ninja) bez podanego typu budował bez optymalizacji i bez
# symboli — ani wydanie, ani próba. Domyślnie Release; tylko gdy projekt buduje się sam, bo jako
# podkatalog bierze typ od tego, kto go włącza.
get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

if(PROJECT_IS_TOP_LEVEL AND NOT multi AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Typ budowania" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32)
  add_compile_definitions(NOMINMAX)
endif()

if(MSVC)
  add_compile_options(/utf-8)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

foreach(chosen IN LISTS CMAKE_CONFIGURATION_TYPES)
  string(TOUPPER "${chosen}" loud)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${loud} "${CMAKE_BINARY_DIR}/bin")
endforeach()

option(TWA_TESTS "Buduj przypadki testowe" OFF)

# talcite wchodzi jako podkatalog, a nie jako pakiet do zainstalowania: obie rzeczy pisze się tu
# równolegle i biblioteka ma się przebudowywać razem z programem, a nie po ręcznej instalacji.
set(TALCITE_DIR "${PROJECT_SOURCE_DIR}/../talcite" CACHE PATH "Katalog biblioteki talcite")

if(NOT EXISTS "${TALCITE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Nie znajduję biblioteki talcite w \"${TALCITE_DIR}\". "
                      "Podaj katalog przez -DTALCITE_DIR=...")
endif()

# Pokazy biblioteki nie należą do budowania programu — wymuszone. Próby biblioteki domyślnie też nie,
# ale `-DTALCITE_TESTS=ON` je włącza: skrypty budujące (scripts/build.cmake) puszczają je tym samym
# toolchainem co program, bo tylko tak wiadomo, że talcite działa z tą biblioteką standardową.
set(TALCITE_DEMOS OFF CACHE BOOL "" FORCE)
set(TALCITE_TESTS OFF CACHE BOOL "Próby biblioteki talcite")

add_subdirectory("${TALCITE_DIR}" talcite)

# Przejściówki do cudzych bibliotek mieszkają obok, w talcite-adapters — talcite nie zawiera
# cudzego kodu, a twa bierze z tego projektu te cele, których używa: pugixml dla NFO, stb dla obrazów.
# Katalog `talcite` już istnieje, więc talcite-adapters go nie dodaje drugi raz.
set(TALCITE_ADAPTERS_DIR "${PROJECT_SOURCE_DIR}/../talcite-adapters"
    CACHE PATH "Katalog przejściówek talcite-adapters")

if(NOT EXISTS "${TALCITE_ADAPTERS_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Nie znajduję projektu talcite-adapters w \"${TALCITE_ADAPTERS_DIR}\". "
                      "Podaj katalog przez -DTALCITE_ADAPTERS_DIR=...")
endif()

set(ADAPTERS_PUGIXML ON CACHE BOOL "" FORCE)
set(ADAPTERS_NLOHMANN ON CACHE BOOL "" FORCE)
set(ADAPTERS_STB ON CACHE BOOL "" FORCE)
set(ADAPTERS_TAGS ON CACHE BOOL "" FORCE)

# TLS dla źródeł metadanych: na Windows Schannel, wbudowany w system, gdzie indziej OpenSSL
# z dystrybucji — użytkownik niczego nie instaluje ani nie wskazuje.
if(WIN32)
  set(ADAPTERS_SCHANNEL ON CACHE BOOL "" FORCE)
  set(TWA_TLS talcite-schannel)
else()
  set(ADAPTERS_OPENSSL ON CACHE BOOL "" FORCE)
  set(TWA_TLS talcite-openssl)
endif()

# Szyfry kanału udostępniania (X25519, AES-GCM, HKDF): na Windows CNG, gdzie indziej ta sama
# libcrypto, która niesie TLS — znowu z systemu.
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

# twa nie ma własnego `third_party`: JSON i XML wchodzą szwem. Przejściówkę nlohmann linkuje
# twa-core PRIVATE, bo wybiera ją jedno miejsce — `codecs.cpp` — a żaden nagłówek publiczny jej
# nie zna; przejściówkę pugixml linkuje ten, kto składa program albo próby, bo `Nfo` szew bierze.
target_link_libraries(twa-core PUBLIC talcite PRIVATE talcite-nlohmann)

# Wersja programu raz, w `project()`: okno „O programie" i User-Agent zapytań do źródeł biorą ją stąd.
target_compile_definitions(twa-core PUBLIC TWA_VERSION="${PROJECT_VERSION}")

# Źródła danych o pozycjach żyją obok rdzenia, nie w nim: rdzeń zna tylko szwy (`Source`,
# `Fetcher`, `Vault` w `source.hpp`), a każde źródło to osobna biblioteka, którą linkuje ten, kto
# składa program albo próby — jak przejściówki talcite.
# Narzędzia wspólne źródeł (kolejka zapytań, odczyt JSON) to też biblioteka obok rdzenia: rdzeń ich
# nie potrzebuje, a każde źródło nad HTTP tak.
add_library(twa-source-kit STATIC sources/kit/kit.cpp sources/kit/kit.hpp)

target_include_directories(twa-source-kit PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sources")

target_link_libraries(twa-source-kit PUBLIC twa-core)

add_library(twa-source-tmdb STATIC sources/tmdb/tmdb.cpp sources/tmdb/tmdb.hpp)

target_link_libraries(twa-source-tmdb PUBLIC twa-source-kit)

add_library(twa-source-tvmaze STATIC sources/tvmaze/tvmaze.cpp sources/tvmaze/tvmaze.hpp)

target_link_libraries(twa-source-tvmaze PUBLIC twa-source-kit)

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

# Demon udostępniania (S1): osobny program obok twa, który twa puszcza wolno, gdy jest coś do
# roboty. Budowanie twa buduje i jego, bo twa szuka go w swoim katalogu. pugixml — dla opisu
# routera w UPnP IGD.
add_executable(twad app/twad.cpp)

target_link_libraries(twad PRIVATE twa-core talcite-pugixml ${TWA_CIPHER})

add_dependencies(twa twad)

# Kontakt w User-Agencie (`twa/wersja (kontakt)`): Wikimedia wymaga go od każdego, kto pyta jej API,
# a bez niego daje najciaśniejszy limit. Wpisuje go ten, kto buduje — adres strony albo poczty;
# domyślnie pusto, bo program nie wysyła niczyich danych bez wiedzy tego, kto go zbudował.
set(TWA_CONTACT "" CACHE STRING "Kontakt w User-Agencie zapytań do źródeł metadanych (adres strony albo poczty)")

target_compile_definitions(twa PRIVATE TWA_CONTACT="${TWA_CONTACT}")

# Manifest Windows: ścieżki dłuższe niż 260 znaków bez przedrostka `\\?\` (`longPathAware`, gdy
# system ma włączone LongPathsEnabled), UTF-8 jako strona kodowa ANSI procesu (`activeCodePage`,
# Windows 10 1903+) — wtedy także cudze biblioteki, które otwierają pliki wąsko, jak stb, dostają
# polskie nazwy — i Windows 10/11 jako system docelowy. MSVC łączy plik .manifest sam; MinGW
# dostaje go zasobem. Demon dostaje ten sam — też otwiera pliki z polskimi nazwami.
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

# Program składa ekran z przejściówkami pugixml (NFO), tags (znaczniki muzyki), stb (obrazy w F3) i TLS
# oraz ze źródłami TMDB, Wikidata i TVmaze — patrz wyżej: szew bierze ten, kto składa.
target_link_libraries(twa PRIVATE twa-core twa-source-tmdb twa-source-tvmaze twa-source-wikidata twa-source-musicbrainz
                      twa-source-coverart twa-source-listenbrainz twa-source-wikipedia talcite-pugixml talcite-tags talcite-stb ${TWA_TLS})

# Języki, skórki i obrazy (logo TMDB do okna „O programie") lądują obok pliku wykonywalnego przy
# każdym budowaniu — program szuka ich tam, gdy w katalogu użytkownika ich nie ma, więc z katalogu
# budowania uruchamia się bez kopiowania.
add_custom_command(TARGET twa POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/lang"
          "$<TARGET_FILE_DIR:twa>/lang"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/skins"
          "$<TARGET_FILE_DIR:twa>/skins"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/images"
          "$<TARGET_FILE_DIR:twa>/images"
  COMMENT "Kopiuję lang/, skins/ i images/ obok twa")

# Instalacja (`cmake --install`): program do `bin/`, dane do `share/twa/` — tam szuka ich
# `paths::installed`, licząc od katalogu programu, więc instalację można przenieść w całości.
# Licencja twa (GPL 3.0 lub późniejsza) i licencje kodu, który wchodzi do pliku wykonywalnego —
# talcite i talcite-adapters (MIT), pugixml i nlohmann/json (MIT), stb_image (MIT albo domena
# publiczna) — idą z programem do `share/doc/twa/`; skórki z Midnight Commandera niosą swoją licencję
# w `skins/`.
include(GNUInstallDirs)

install(TARGETS twa twad RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

install(DIRECTORY lang skins images DESTINATION "${CMAKE_INSTALL_DATADIR}/twa")

install(FILES LICENSE NOTICES.md DESTINATION "${CMAKE_INSTALL_DOCDIR}")

install(FILES "${TALCITE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DOCDIR}/talcite")

install(FILES "${TALCITE_ADAPTERS_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DOCDIR}/talcite-adapters")

install(FILES "${TALCITE_ADAPTERS_DIR}/pugixml/third_party/LICENSE.md"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}/pugixml")

install(FILES "${TALCITE_ADAPTERS_DIR}/nlohmann/third_party/LICENSE.MIT"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}/nlohmann")

if(TWA_TESTS)
  enable_testing()
  add_subdirectory(test)
endif()
