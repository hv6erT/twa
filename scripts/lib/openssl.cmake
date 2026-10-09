# OpenSSL dla celów spoza Windows. Każda funkcja oddaje zmienne dla FindOpenSSL przez `result`
# (lista -D… do konfiguracji).

# --- Linux: nagłówki 3.0 i zaślepki -------------------------------------------------------------------
# Program linkuje z libssl.so.3 i libcrypto.so.3 systemu, których nie wozimy. Linker potrzebuje tylko
# nazw symboli z wersjami i nazwy biblioteki (SONAME), więc zamiast bibliotek z cudzego systemu
# budujemy zaślepki: puste funkcje z tej samej listy (scripts/openssl/*.symbols, wyjęte raz
# z libssl3 3.0.2 Ubuntu 22.04) i ze skryptem wersji. Program dostaje wpisy NEEDED libssl.so.3
# i libcrypto.so.3 i symbole w wersjach OPENSSL_3.0.0 (kilka OPENSSL_3.0.3) — działa z każdym
# OpenSSL 3. Zaślepki nie trafiają do żadnej paczki.
#
# Nagłówki z libssl-dev 3.0.2 dla amd64. Jedyny plik zależny od procesora, configuration.h, dla
# aarch64 różni się dwiema rzeczami, których program nie dotyka (RC4_INT i silnik PadLock) —
# porównane na libssl-dev 3.5.5 obu procesorów; dlatego te same nagłówki idą dla obu.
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

  # Bez RUNPATH do zaślepek: próby w drzewie budowy biegną z OpenSSL systemu, jak program po
  # instalacji.
  set(${result}
      "-DOPENSSL_INCLUDE_DIR=${include}"
      "-DOPENSSL_SSL_LIBRARY=${libs}/libssl.so.3"
      "-DOPENSSL_CRYPTO_LIBRARY=${libs}/libcrypto.so.3"
      -DCMAKE_SKIP_BUILD_RPATH=ON
      PARENT_SCOPE)
endfunction()

# Zaślepka jednej biblioteki: źródło z pustymi funkcjami, skrypt wersji (węzły w kolejności z listy,
# każdy dziedziczy po poprzednim, jak w OpenSSL) i biblioteka współdzielona z właściwym SONAME.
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

# --- FreeBSD: OpenSSL z systemu bazowego wydania -----------------------------------------------------
# base.txz wydania (14.4, 15.1) sprawdzamy skrótem z jego MANIFEST — tym samym, którym sprawdza go
# instalator FreeBSD. Wyjmujemy tylko nagłówki OpenSSL i biblioteki (prawdziwe pliki, nie dowiązania:
# te nie rozpakują się na Windows), resztę systemu daje Zig.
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
      message(FATAL_ERROR "Nie pobrałem MANIFEST FreeBSD ${release} (${arch}): ${status}")
    endif()

    file(STRINGS "${manifest}" entries REGEX "^base\\.txz\t")

    if(NOT entries)
      message(FATAL_ERROR "MANIFEST FreeBSD ${release} nie wymienia base.txz.")
    endif()

    list(GET entries 0 entry)
    string(REPLACE "\t" ";" fields "${entry}")
    list(GET fields 1 sha256)

    set(archive "${twa_cache}/freebsd-${release}-${arch}-base.txz")
    twa_file_hashed("${archive}" "${sha256}" ready)

    if(NOT ready)
      message(STATUS "Pobieram base.txz FreeBSD ${release} (${arch})")

      file(DOWNLOAD "${base}/base.txz" "${archive}" EXPECTED_HASH SHA256=${sha256} STATUS status TLS_VERIFY ON
           INACTIVITY_TIMEOUT 60)
      list(GET status 0 code)

      if(NOT code EQUAL 0)
        message(FATAL_ERROR "Nie pobrałem base.txz FreeBSD ${release} (${arch}): ${status}")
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
    message(FATAL_ERROR "W base.txz FreeBSD ${release} nie ma libssl albo libcrypto tam, gdzie się spodziewałem.")
  endif()

  list(GET crypto 0 crypto)
  list(GET ssl 0 ssl)

  # Jak na Linuksie: próby na FreeBSD biegną z bibliotekami systemu, nie z wyjętych z base.txz.
  set(${result}
      "-DOPENSSL_INCLUDE_DIR=${where}/base/usr/include"
      "-DOPENSSL_SSL_LIBRARY=${ssl}"
      "-DOPENSSL_CRYPTO_LIBRARY=${crypto}"
      -DCMAKE_SKIP_BUILD_RPATH=ON
      PARENT_SCOPE)
endfunction()

# --- macOS: OpenSSL 3.5 statycznie, uniwersalnie --------------------------------------------------------
# macOS nie ma OpenSSL dla programów (systemowe LibreSSL jest bez nagłówków), więc wkompilowujemy
# OpenSSL 3.5 LTS: osobno dla arm64 i x86_64, potem `lipo` w jedną bibliotekę. Configure to Perl —
# macOS go ma. Licencja Apache 2.0 jedzie z programem (LICENSE.txt do share/doc/twa/openssl).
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
