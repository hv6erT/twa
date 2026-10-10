# Helpers of the build script: host detection, download with hash check, unpacking, running commands.

# --- Host ---------------------------------------------------------------------------------------------
# In script mode CMake does not know the host processor (`CMAKE_HOST_SYSTEM_PROCESSOR` is empty), so
# we ask the system directly and reduce the names to two: x86_64 and aarch64.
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
    message(FATAL_ERROR "Unknown host processor: ${machine}.")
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

# --- Dependencies ---------------------------------------------------------------------------------------
# `twa_dep` only records the description (deps.cmake); `twa_fetch` downloads it, and only once some
# target needs it.
function(twa_dep id)
  cmake_parse_arguments(PARSE_ARGV 1 one "" "FILE;SHA256" "URLS")

  if(NOT one_FILE OR NOT one_URLS)
    message(FATAL_ERROR "Dependency ${id} has no file or no URLs.")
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

# Downloads into `out/cache` and checks the hash. A file already there with the right hash is kept,
# including one placed there by hand without a network. An empty hash marks a dependency that is not
# pinned yet: the file is downloaded, the script prints its hash and stops.
function(twa_fetch id result)
  get_property(known GLOBAL PROPERTY twa_dep_${id}_known)

  if(NOT known)
    message(FATAL_ERROR "Dependency ${id} is not in scripts/lib/deps.cmake.")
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
    message(STATUS "Downloading ${name} from ${url}")

    file(REMOVE "${partial}")
    file(DOWNLOAD "${url}" "${partial}" STATUS status TLS_VERIFY ON INACTIVITY_TIMEOUT 60)

    list(GET status 0 code)

    if(NOT code EQUAL 0)
      list(GET status 1 why)
      message(STATUS "  failed: ${why}")
      continue()
    endif()

    file(SHA256 "${partial}" got)

    if(NOT wanted)
      message(FATAL_ERROR "${id} has no pinned hash yet. The downloaded file (${partial}) has "
                          "SHA-256 ${got}. Verify it with the publisher and enter it in scripts/lib/deps.cmake.")
    endif()

    if(NOT got STREQUAL wanted)
      message(STATUS "  wrong hash: ${got}, expected ${wanted}")
      continue()
    endif()

    file(RENAME "${partial}" "${path}")

    set(${result} "${path}" PARENT_SCOPE)
    return()
  endforeach()

  file(REMOVE "${partial}")

  message(FATAL_ERROR "Could not download ${name} from any URL.")
endfunction()

# Unpacks a dependency once, into `out/tools/<id>`. A stamp holding the hash says that unpacking
# finished; an interrupted unpacking starts over instead of leaving half a tool behind.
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

  message(STATUS "Unpacking ${id}")

  file(REMOVE_RECURSE "${where}")
  file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${where}")
  file(WRITE "${stamp}" "${wanted}")

  set(${result} "${where}" PARENT_SCOPE)
endfunction()

# The only directory inside; tool archives have a single top-level directory.
function(twa_single_dir parent result)
  file(GLOB inside LIST_DIRECTORIES TRUE "${parent}/*")
  list(FILTER inside EXCLUDE REGEX "/\\.twa-")

  list(LENGTH inside count)

  if(NOT count EQUAL 1)
    message(FATAL_ERROR "Expected one directory in ${parent}, found ${count}.")
  endif()

  set(${result} "${inside}" PARENT_SCOPE)
endfunction()

# --- Running --------------------------------------------------------------------------------------------
# Runs a command and stops the whole script on failure; output goes to the screen, as when run by hand.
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
    message(FATAL_ERROR "Command failed (${code}): ${shown}")
  endif()
endfunction()

# A program from PATH, or empty.
function(twa_which name result)
  find_program(found NAMES ${name} NO_CACHE)

  if(found)
    set(${result} "${found}" PARENT_SCOPE)
  else()
    set(${result} "" PARENT_SCOPE)
  endif()
endfunction()
