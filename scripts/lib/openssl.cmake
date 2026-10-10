# OpenSSL for the targets other than Windows. Each function returns the variables for FindOpenSSL
# through `result` (a list of -D… options for the configure step).

# --- Linux: 3.0 headers and stubs ---------------------------------------------------------------------
# The program links against the system's libssl.so.3 and libcrypto.so.3, which we do not ship. The
# linker needs only the versioned symbol names and the library name (SONAME), so instead of libraries
# taken from another system we build stubs: empty functions from the same list
# (scripts/openssl/*.symbols, extracted once from libssl3 3.0.2 of Ubuntu 22.04) plus a version
# script. The program gets NEEDED entries for libssl.so.3 and libcrypto.so.3 and symbols at version
# OPENSSL_3.0.0 (a few at OPENSSL_3.0.3), so it works with any OpenSSL 3. The stubs go into no
# package.
#
# Headers from libssl-dev 3.0.2 for amd64. The only processor-dependent file, configuration.h,
# differs on aarch64 in two things the program does not touch (RC4_INT and the PadLock engine), as a
# comparison of libssl-dev 3.5.5 for both processors shows; hence the same headers serve both.
function(twa_openssl_linux zig zig_target where result)
  twa_fetch(openssl-linux-headers deb)

  set(include "${where}/include")
  set(stamp "${where}/.twa-headers")

  get_property(wanted GLOBAL PROPERTY twa_dep_openssl-linux-headers_sha256)

  set(have "")

  if(EXISTS "${stamp}")
    file(READ "${stamp}" have)
  endif()

  if(NOT have STREQUAL wanted)
    file(REMOVE_RECURSE "${where}/deb" "${include}")
    file(ARCHIVE_EXTRACT INPUT "${deb}" DESTINATION "${where}/deb")

    file(GLOB inner "${where}/deb/data.tar.*")
    file(ARCHIVE_EXTRACT INPUT "${inner}" DESTINATION "${where}/deb/data" PATTERNS "usr/include")

    file(COPY "${where}/deb/data/usr/include/openssl" DESTINATION "${include}")
    file(GLOB configured "${where}/deb/data/usr/include/*-linux-gnu/openssl/*.h")
    file(COPY ${configured} DESTINATION "${include}/openssl")

    file(REMOVE_RECURSE "${where}/deb")
    file(WRITE "${stamp}" "${wanted}")
  endif()

  set(libs "${where}/stubs")
  file(MAKE_DIRECTORY "${libs}")

  foreach(library ssl crypto)
    twa_openssl_stub(${library} "${zig}" "${zig_target}" "${libs}")
  endforeach()

  # No RUNPATH to the stubs: tests in the build tree run against the system OpenSSL, like the
  # installed program.
  set(${result}
      "-DOPENSSL_INCLUDE_DIR=${include}"
      "-DOPENSSL_SSL_LIBRARY=${libs}/libssl.so.3"
      "-DOPENSSL_CRYPTO_LIBRARY=${libs}/libcrypto.so.3"
      -DCMAKE_SKIP_BUILD_RPATH=ON
      PARENT_SCOPE)
endfunction()

# Builds the stub of one library: a source with empty functions, a version script (nodes in list
# order, each inheriting from the previous one, as in OpenSSL) and a shared library with the right
# SONAME.
function(twa_openssl_stub library zig zig_target libs)
  set(list "${twa_scripts}/openssl/lib${library}.symbols")
  set(made "${libs}/lib${library}.so.3")

  if(EXISTS "${made}" AND "${made}" IS_NEWER_THAN "${list}")
    return()
  endif()

  file(STRINGS "${list}" lines)

  set(source "")
  set(nodes "")

  foreach(line IN LISTS lines)
    string(REPLACE " " ";" parts "${line}")
    list(GET parts 0 node)
    list(GET parts 1 symbol)

    string(APPEND source "void ${symbol}(void) {}\n")

    string(MAKE_C_IDENTIFIER "${node}" key)

    if(NOT node IN_LIST nodes)
      list(APPEND nodes "${node}")
      set(symbols_${key} "")
    endif()

    string(APPEND symbols_${key} "    ${symbol};\n")
  endforeach()

  set(script "")
  set(previous "")

  foreach(node IN LISTS nodes)
    string(MAKE_C_IDENTIFIER "${node}" key)

    if(previous)
      string(APPEND script "${node} {\n  global:\n${symbols_${key}}} ${previous};\n")
    else()
      string(APPEND script "${node} {\n  global:\n${symbols_${key}}  local: *;\n};\n")
    endif()

    set(previous "${node}")
  endforeach()

  file(WRITE "${libs}/lib${library}.c" "${source}")
  file(WRITE "${libs}/lib${library}.map" "${script}")

  twa_run(COMMAND "${zig}" cc -target "${zig_target}" -shared -fPIC -o "${made}" "${libs}/lib${library}.c"
                  "-Wl,--version-script=${libs}/lib${library}.map" "-Wl,-soname,lib${library}.so.3"
          WORKING_DIRECTORY "${libs}")
endfunction()

# --- FreeBSD: OpenSSL from the release's base system -------------------------------------------------
# The release's base.txz (14.4, 15.1) is verified with the hash from its MANIFEST, the same hash the
# FreeBSD installer checks. Only the OpenSSL headers and libraries are extracted (real files, not
# symbolic links, which do not unpack on Windows); Zig provides the rest of the system.
function(twa_openssl_freebsd branch arch where result)
  set(release "${twa_freebsd_${branch}}")

  if(arch STREQUAL "aarch64")
    set(path "arm64/aarch64")
  else()
    set(path "amd64")
  endif()

  set(base "https://download.freebsd.org/releases/${path}/${release}")
  set(stamp "${where}/.twa-base")

  if(NOT EXISTS "${stamp}")
    file(MAKE_DIRECTORY "${where}" "${twa_cache}")

    set(manifest "${twa_cache}/freebsd-${release}-${arch}-MANIFEST")
    file(DOWNLOAD "${base}/MANIFEST" "${manifest}" STATUS status TLS_VERIFY ON)
    list(GET status 0 code)

    if(NOT code EQUAL 0)
      message(FATAL_ERROR "Could not download the MANIFEST of FreeBSD ${release} (${arch}): ${status}")
    endif()

    file(STRINGS "${manifest}" entries REGEX "^base\\.txz\t")

    if(NOT entries)
      message(FATAL_ERROR "The MANIFEST of FreeBSD ${release} does not list base.txz.")
    endif()

    list(GET entries 0 entry)
    string(REPLACE "\t" ";" fields "${entry}")
    list(GET fields 1 sha256)

    set(archive "${twa_cache}/freebsd-${release}-${arch}-base.txz")
    twa_file_hashed("${archive}" "${sha256}" ready)

    if(NOT ready)
      message(STATUS "Downloading base.txz of FreeBSD ${release} (${arch})")

      file(DOWNLOAD "${base}/base.txz" "${archive}" EXPECTED_HASH SHA256=${sha256} STATUS status TLS_VERIFY ON
           INACTIVITY_TIMEOUT 60)
      list(GET status 0 code)

      if(NOT code EQUAL 0)
        message(FATAL_ERROR "Could not download base.txz of FreeBSD ${release} (${arch}): ${status}")
      endif()
    endif()

    file(REMOVE_RECURSE "${where}/base")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${where}/base"
         PATTERNS "./usr/include/openssl" "./lib/libcrypto.so.*" "./usr/lib/libssl.so.*"
                  "usr/include/openssl" "lib/libcrypto.so.*" "usr/lib/libssl.so.*")

    file(WRITE "${stamp}" "${sha256}")
  endif()

  file(GLOB crypto "${where}/base/lib/libcrypto.so.[0-9]*")
  file(GLOB ssl "${where}/base/usr/lib/libssl.so.[0-9]*")

  if(NOT crypto OR NOT ssl)
    message(FATAL_ERROR "base.txz of FreeBSD ${release} has no libssl or libcrypto where they were expected.")
  endif()

  list(GET crypto 0 crypto)
  list(GET ssl 0 ssl)

  # As on Linux: tests on FreeBSD run against the system libraries, not the ones extracted from base.txz.
  set(${result}
      "-DOPENSSL_INCLUDE_DIR=${where}/base/usr/include"
      "-DOPENSSL_SSL_LIBRARY=${ssl}"
      "-DOPENSSL_CRYPTO_LIBRARY=${crypto}"
      -DCMAKE_SKIP_BUILD_RPATH=ON
      PARENT_SCOPE)
endfunction()

# --- macOS: OpenSSL 3.5, static and universal -----------------------------------------------------------
# macOS offers no OpenSSL to programs (the system LibreSSL comes without headers), so we compile in
# OpenSSL 3.5 LTS: separately for arm64 and x86_64, then `lipo` joins them into one library. Configure
# is a Perl script, and macOS has Perl. The Apache 2.0 license ships with the program (LICENSE.txt
# goes to share/doc/twa/openssl).
function(twa_openssl_macos where deployment result)
  set(prefix "${where}/universal")
  set(stamp "${where}/.twa-built")

  get_property(wanted GLOBAL PROPERTY twa_dep_openssl-source_sha256)

  set(have "")

  if(EXISTS "${stamp}")
    file(READ "${stamp}" have)
  endif()

  if(NOT have STREQUAL wanted)
    twa_unpack(openssl-source unpacked)
    twa_single_dir("${unpacked}" source)

    file(REMOVE_RECURSE "${prefix}")

    foreach(arch arm64 x86_64)
      set(built "${where}/build-${arch}")
      file(REMOVE_RECURSE "${built}")
      file(MAKE_DIRECTORY "${built}")

      twa_run(COMMAND perl "${source}/Configure" darwin64-${arch}-cc no-shared no-tests no-docs
                      "--prefix=${where}/install-${arch}" "-mmacosx-version-min=${deployment}"
              WORKING_DIRECTORY "${built}")
      twa_run(COMMAND make -j${twa_host_cores} WORKING_DIRECTORY "${built}")
      twa_run(COMMAND make install_sw WORKING_DIRECTORY "${built}")
    endforeach()

    file(MAKE_DIRECTORY "${prefix}/lib")
    file(COPY "${where}/install-arm64/include" DESTINATION "${prefix}")

    foreach(library ssl crypto)
      twa_run(COMMAND lipo -create "${where}/install-arm64/lib/lib${library}.a" "${where}/install-x86_64/lib/lib${library}.a"
                      -output "${prefix}/lib/lib${library}.a")
    endforeach()

    file(COPY "${source}/LICENSE.txt" DESTINATION "${prefix}")
    file(WRITE "${stamp}" "${wanted}")
  endif()

  set(${result} "-DOPENSSL_ROOT_DIR=${prefix}" "-DOPENSSL_USE_STATIC_LIBS=TRUE" PARENT_SCOPE)
endfunction()
