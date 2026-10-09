# Pomocnicy skryptu budującego: host, pobieranie ze sprawdzeniem skrótu, rozpakowanie, uruchamianie.

# --- Host ---------------------------------------------------------------------------------------------
# W trybie skryptowym CMake nie zna procesora hosta (`CMAKE_HOST_SYSTEM_PROCESSOR` jest pusty), więc
# pytamy system wprost i sprowadzamy nazwy do dwóch: x86_64 i aarch64.
function(twa_detect_host)
  if(CMAKE_HOST_WIN32)
    set(os windows)
  elseif(CMAKE_HOST_APPLE)
    set(os darwin)
  elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "FreeBSD")
    set(os freebsd)
  else()
    set(os linux)
  endif()

  cmake_host_system_information(RESULT machine QUERY OS_PLATFORM)
  string(TOLOWER "${machine}" machine)

  if(machine MATCHES "^(x86_64|amd64|x64)$")
    set(arch x86_64)
  elseif(machine MATCHES "^(aarch64|arm64)$")
    set(arch aarch64)
  else()
    message(FATAL_ERROR "Nie znam procesora hosta: ${machine}.")
  endif()

  cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)

  set(twa_host_os ${os} PARENT_SCOPE)
  set(twa_host_arch ${arch} PARENT_SCOPE)
  set(twa_host_cores ${cores} PARENT_SCOPE)

  if(os STREQUAL "windows")
    set(twa_exe ".exe" PARENT_SCOPE)
  else()
    set(twa_exe "" PARENT_SCOPE)
  endif()
endfunction()

# --- Zależności -----------------------------------------------------------------------------------------
# `twa_dep` tylko zapisuje opis (deps.cmake); pobiera `twa_fetch`, i to dopiero wtedy, gdy któryś cel
# danej rzeczy potrzebuje.
function(twa_dep id)
  cmake_parse_arguments(PARSE_ARGV 1 one "" "FILE;SHA256" "URLS")

  if(NOT one_FILE OR NOT one_URLS)
    message(FATAL_ERROR "Zależność ${id} bez pliku albo bez adresów.")
  endif()

  set_property(GLOBAL PROPERTY twa_dep_${id}_file "${one_FILE}")
  set_property(GLOBAL PROPERTY twa_dep_${id}_sha256 "${one_SHA256}")
  set_property(GLOBAL PROPERTY twa_dep_${id}_urls "${one_URLS}")
  set_property(GLOBAL PROPERTY twa_dep_${id}_known TRUE)
endfunction()

function(twa_file_hashed path wanted result)
  set(${result} FALSE PARENT_SCOPE)

  if(EXISTS "${path}")
    file(SHA256 "${path}" got)

    if(got STREQUAL wanted)
      set(${result} TRUE PARENT_SCOPE)
    endif()
  endif()
endfunction()

# Pobiera do `out/cache` i sprawdza skrót. Plik, który już leży z dobrym skrótem, zostaje — także
# podłożony ręcznie, bez sieci. Skrót pusty to zależność jeszcze nie przypięta: plik przychodzi, skrypt
# pokazuje jego skrót i stoi.
function(twa_fetch id result)
  get_property(known GLOBAL PROPERTY twa_dep_${id}_known)

  if(NOT known)
    message(FATAL_ERROR "Nie ma zależności ${id} w scripts/lib/deps.cmake.")
  endif()

  get_property(name GLOBAL PROPERTY twa_dep_${id}_file)
  get_property(wanted GLOBAL PROPERTY twa_dep_${id}_sha256)
  get_property(urls GLOBAL PROPERTY twa_dep_${id}_urls)

  set(path "${twa_cache}/${name}")

  if(wanted)
    twa_file_hashed("${path}" "${wanted}" ready)

    if(ready)
      set(${result} "${path}" PARENT_SCOPE)
      return()
    endif()
  endif()

  file(MAKE_DIRECTORY "${twa_cache}")

  set(partial "${path}.part")

  foreach(url IN LISTS urls)
    message(STATUS "Pobieram ${name} z ${url}")

    file(REMOVE "${partial}")
    file(DOWNLOAD "${url}" "${partial}" STATUS status TLS_VERIFY ON INACTIVITY_TIMEOUT 60)

    list(GET status 0 code)

    if(NOT code EQUAL 0)
      list(GET status 1 why)
      message(STATUS "  nie wyszło: ${why}")
      continue()
    endif()

    file(SHA256 "${partial}" got)

    if(NOT wanted)
      message(FATAL_ERROR "${id} nie ma jeszcze przypiętego skrótu. Pobrany plik (${partial}) ma "
                          "SHA-256 ${got}. Sprawdź go u wydawcy i wpisz do scripts/lib/deps.cmake.")
    endif()

    if(NOT got STREQUAL wanted)
      message(STATUS "  zły skrót: ${got}, a miał być ${wanted}")
      continue()
    endif()

    file(RENAME "${partial}" "${path}")

    set(${result} "${path}" PARENT_SCOPE)
    return()
  endforeach()

  file(REMOVE "${partial}")

  message(FATAL_ERROR "Nie udało się pobrać ${name} z żadnego adresu.")
endfunction()

# Rozpakowuje zależność raz, do `out/tools/<id>`. Znacznik ze skrótem mówi, że rozpakowanie się
# skończyło — przerwane rozpakowanie zaczyna się od nowa, zamiast zostawić pół narzędzia.
function(twa_unpack id result)
  twa_fetch(${id} archive)

  get_property(wanted GLOBAL PROPERTY twa_dep_${id}_sha256)

  set(where "${twa_tools}/${id}")
  set(stamp "${where}/.twa-unpacked")

  if(EXISTS "${stamp}")
    file(READ "${stamp}" was)

    if(was STREQUAL wanted)
      set(${result} "${where}" PARENT_SCOPE)
      return()
    endif()
  endif()

  message(STATUS "Rozpakowuję ${id}")

  file(REMOVE_RECURSE "${where}")
  file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${where}")
  file(WRITE "${stamp}" "${wanted}")

  set(${result} "${where}" PARENT_SCOPE)
endfunction()

# Jedyny katalog w środku — archiwa narzędzi mają jeden katalog na wierzchu.
function(twa_single_dir parent result)
  file(GLOB inside LIST_DIRECTORIES TRUE "${parent}/*")
  list(FILTER inside EXCLUDE REGEX "/\\.twa-")

  list(LENGTH inside count)

  if(NOT count EQUAL 1)
    message(FATAL_ERROR "W ${parent} miał być jeden katalog, a jest ${count}.")
  endif()

  set(${result} "${inside}" PARENT_SCOPE)
endfunction()

# --- Uruchamianie ---------------------------------------------------------------------------------------
# Polecenie z przerwaniem całości przy błędzie; wyjście idzie na ekran, jak przy ręcznym wywołaniu.
function(twa_run)
  cmake_parse_arguments(PARSE_ARGV 0 one "" "WORKING_DIRECTORY;RESULT" "COMMAND;ENVIRONMENT")

  set(command ${one_COMMAND})

  if(one_ENVIRONMENT)
    set(command "${CMAKE_COMMAND}" -E env ${one_ENVIRONMENT} ${one_COMMAND})
  endif()

  if(NOT one_WORKING_DIRECTORY)
    set(one_WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  endif()

  execute_process(COMMAND ${command} WORKING_DIRECTORY "${one_WORKING_DIRECTORY}" RESULT_VARIABLE code)

  if(one_RESULT)
    set(${one_RESULT} ${code} PARENT_SCOPE)
  elseif(NOT code EQUAL 0)
    list(JOIN one_COMMAND " " shown)
    message(FATAL_ERROR "Polecenie się nie udało (${code}): ${shown}")
  endif()
endfunction()

# Program z PATH albo nic.
function(twa_which name result)
  find_program(found NAMES ${name} NO_CACHE)

  if(found)
    set(${result} "${found}" PARENT_SCOPE)
  else()
    set(${result} "" PARENT_SCOPE)
  endif()
endfunction()
