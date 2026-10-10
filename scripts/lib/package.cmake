# Packages from the install tree (`cmake --install` into stage/): bin/twa and bin/twad, share/twa
# (languages, skins, images), share/doc/twa (licenses). The program looks for its data in ../share/twa
# relative to itself, so the same layout works everywhere: in an archive, in /usr, in /usr/local and
# in Program Files.
#
# There is one package description, in English, the program's default language. The author appears
# under a pseudonym, also where a package asks for a vendor, publisher or identifier.
set(twa_author "hv6erT")
set(twa_copyright "Copyright © 2026 ${twa_author}")
set(twa_license "GPL-3.0-or-later")
set(twa_summary "Terminal file manager for film and music libraries")
set(twa_description
    "twa tidies film, series and music libraries with a plan before every change, undo, "
    "and metadata from TMDB, TVmaze, Wikidata and MusicBrainz.")

function(twa_package kind name stage root)
  file(MAKE_DIRECTORY "${twa_packages}")

  if(kind STREQUAL "zip" OR kind STREQUAL "txz")
    twa_package_archive(${kind} ${name} "${stage}" "${root}")
  elseif(kind STREQUAL "deb" OR kind STREQUAL "rpm")
    twa_package_nfpm(${kind} ${name} "${stage}" "${root}")
  elseif(kind STREQUAL "nsis")
    twa_package_nsis(${name} "${stage}" "${root}")
  elseif(kind STREQUAL "pkg")
    twa_target_get(${name} SYSTEM system)

    if(system STREQUAL "freebsd")
      twa_package_freebsd(${name} "${stage}" "${root}")
    else()
      twa_package_macos_pkg(${name} "${stage}" "${root}")
    endif()
  elseif(kind STREQUAL "dmg")
    twa_package_dmg(${name} "${stage}" "${root}")
  else()
    message(FATAL_ERROR "Unknown package kind ${kind}.")
  endif()
endfunction()

# --- Archives ---------------------------------------------------------------------------------------------
# A top-level twa-<version> directory, so that the archive unpacked next to others does not mix with them.
function(twa_package_archive kind name stage root)
  set(top "twa-${twa_version}")
  set(holder "${root}/archive")

  file(REMOVE_RECURSE "${holder}")
  file(MAKE_DIRECTORY "${holder}")
  file(COPY "${stage}/" DESTINATION "${holder}/${top}")

  if(kind STREQUAL "zip")
    set(made "${twa_packages}/twa-${twa_version}-${name}.zip")
    twa_run(COMMAND "${CMAKE_COMMAND}" -E tar cf "${made}" --format=zip "${top}" WORKING_DIRECTORY "${holder}")
  else()
    set(made "${twa_packages}/twa-${twa_version}-${name}.tar.xz")
    twa_run(COMMAND "${CMAKE_COMMAND}" -E tar cJf "${made}" "${top}" WORKING_DIRECTORY "${holder}")
  endif()

  file(REMOVE_RECURSE "${holder}")

  message(STATUS "Package: ${made}")
endfunction()

# --- .deb and .rpm (nfpm) -----------------------------------------------------------------------------------
# One binary for all distributions (glibc 2.31, libc++ built in); the dependencies are OpenSSL 3 and
# glibc. Ubuntu 24.04 renamed the package to libssl3t64, so the .deb accepts both names.
# Description: the first line is the summary (Debian and rpm show it in listings), the second its
# continuation.
function(twa_package_nfpm kind name stage root)
  twa_host_tool(nfpm nfpm)
  twa_target_get(${name} ARCH arch)

  if(arch STREQUAL "aarch64")
    set(goarch arm64)
  else()
    set(goarch amd64)
  endif()

  set(config "${root}/nfpm.yaml")

  # Debian wants /usr/share/doc/<package>/copyright in the package; the full GPL text is in the
  # system's common-licenses.
  file(WRITE "${root}/copyright"
       "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/\n"
       "Upstream-Name: twa\n"
       "\n"
       "Files: *\n"
       "Copyright: 2026 ${twa_author}\n"
       "License: GPL-3+\n"
       " On Debian systems the full text of the GNU General Public License version 3\n"
       " is in /usr/share/common-licenses/GPL-3. Licences of the code built into twa\n"
       " are listed in /usr/share/doc/twa/NOTICES.md.\n")

  string(JOIN "" description ${twa_description})

  file(WRITE "${config}"
       "name: twa\n"
       "arch: ${goarch}\n"
       "platform: linux\n"
       "version: ${twa_version}\n"
       "maintainer: \"${maintainer}\"\n"
       "vendor: \"${twa_author}\"\n"
       "license: \"${twa_license}\"\n"
       "section: utils\n"
       "description: |-\n"
       "  ${twa_summary}\n"
       "  ${description}\n"
       "contents:\n"
       "  - src: \"${stage}/bin/twa\"\n"
       "    dst: /usr/bin/twa\n"
       "    file_info:\n"
       "      mode: 0755\n"
       "  - src: \"${stage}/bin/twad\"\n"
       "    dst: /usr/bin/twad\n"
       "    file_info:\n"
       "      mode: 0755\n"
       "  - src: \"${stage}/share/twa\"\n"
       "    dst: /usr/share/twa\n"
       "    type: tree\n"
       "  - src: \"${stage}/share/doc/twa\"\n"
       "    dst: /usr/share/doc/twa\n"
       "    type: tree\n"
       "  - src: \"${root}/copyright\"\n"
       "    dst: /usr/share/doc/twa/copyright\n"
       "    packager: deb\n"
       "overrides:\n"
       "  deb:\n"
       "    depends:\n"
       "      - \"libc6 (>= 2.31)\"\n"
       "      - \"libssl3 | libssl3t64\"\n"
       "  rpm:\n"
       "    depends:\n"
       "      - \"glibc >= 2.31\"\n"
       "      - \"openssl-libs >= 1:3.0\"\n")

  twa_run(COMMAND "${nfpm}" package --config "${config}" --packager ${kind} --target "${twa_packages}"
          WORKING_DIRECTORY "${root}")

  message(STATUS "${kind} package for ${name} in ${twa_packages}")
endfunction()

# --- Windows installer (NSIS) --------------------------------------------------------------------------------
# Installs into Program Files\twa with the same layout (bin, share), registers itself in the list of
# installed apps with an uninstaller, and adds a Start menu shortcut that opens twa in a console.
# makensis from PATH takes precedence; otherwise NSIS from deps.cmake, run directly on Windows and
# through Wine on Linux.
function(twa_package_nsis name stage root)
  twa_target_get(${name} ARCH arch)

  twa_which(makensis makensis_path)

  if(makensis_path)
    set(run "${makensis_path}")
  else()
    twa_unpack(nsis nsis)
    twa_single_dir("${nsis}" nsis_root)

    if(CMAKE_HOST_WIN32)
      set(run "${nsis_root}/makensis.exe")
    else()
      twa_which(wine wine)

      if(NOT wine)
        message(STATUS "Skipping the ${name} installer: no makensis, and no Wine to run NSIS.")
        return()
      endif()

      set(run "${wine}" "${nsis_root}/makensis.exe")
    endif()
  endif()

  if(arch STREQUAL "aarch64")
    set(nsis_arch arm64)
  else()
    set(nsis_arch x64)
  endif()

  set(made "${twa_packages}/twa-${twa_version}-${name}-setup.exe")

  file(TO_NATIVE_PATH "${stage}" stage_native)
  file(TO_NATIVE_PATH "${made}" made_native)

  if(NOT CMAKE_HOST_WIN32 AND NOT makensis_path)
    # Under Wine, makensis.exe sees Linux paths through drive Z:.
    string(REPLACE "/" "\\" stage_native "Z:${stage}")
    string(REPLACE "/" "\\" made_native "Z:${made}")
  endif()

  configure_file("${twa_scripts}/package/twa.nsi.in" "${root}/twa.nsi" @ONLY)

  # The template is UTF-8 without a BOM ("©" in the copyright); unless told so, makensis would read
  # it in the system code page.
  twa_run(COMMAND ${run} -V2 -INPUTCHARSET UTF8 "${root}/twa.nsi" WORKING_DIRECTORY "${root}")

  message(STATUS "Package: ${made}")
endfunction()

# --- FreeBSD (.pkg) ----------------------------------------------------------------------------------------------
# The package is assembled by `pkg create`, a FreeBSD tool. On another host only the archive is made,
# and the .pkg is produced when the tests run on FreeBSD (the same script, steps test and package).
function(twa_package_freebsd name stage root)
  twa_which(pkg pkg)

  if(NOT twa_host_os STREQUAL "freebsd" OR NOT pkg)
    message(STATUS "Skipping the .pkg package for ${name}: only FreeBSD can assemble it (pkg create).")
    return()
  endif()

  twa_target_get(${name} ARCH arch)
  twa_target_get(${name} FREEBSD branch)

  if(arch STREQUAL "aarch64")
    set(abi_arch aarch64)
  else()
    set(abi_arch amd64)
  endif()

  set(tree "${root}/pkg-root")
  file(REMOVE_RECURSE "${tree}")
  file(COPY "${stage}/" DESTINATION "${tree}/usr/local")

  string(JOIN "" description ${twa_description})

  file(WRITE "${root}/+MANIFEST"
       "name: twa\n"
       "version: \"${twa_version}\"\n"
       "origin: sysutils/twa\n"
       "comment: \"${twa_summary}\"\n"
       "desc: \"${description}\"\n"
       "maintainer: \"${maintainer}\"\n"
       "www: \"\"\n"
       "licenselogic: \"single\"\n"
       "licenses: [\"GPLv3+\"]\n"
       "prefix: /usr/local\n"
       "abi: \"FreeBSD:${branch}:${abi_arch}\"\n")

  # File list relative to the prefix (/usr/local), as in ports.
  file(GLOB_RECURSE files LIST_DIRECTORIES false RELATIVE "${tree}/usr/local" "${tree}/usr/local/*")
  list(JOIN files "\n" listed)
  file(WRITE "${root}/plist" "${listed}\n")

  twa_run(COMMAND "${pkg}" create -M "${root}/+MANIFEST" -p "${root}/plist" -r "${tree}" -o "${twa_packages}"
          WORKING_DIRECTORY "${root}")

  message(STATUS "pkg package for ${name} in ${twa_packages}")
endfunction()

# --- macOS (.pkg and .dmg): only on a Mac, untested --------------------------------------------------------------
# Unsigned: Gatekeeper warns when the package is opened. Signing and notarization need an Apple
# Developer account; with one, `codesign` and `notarytool` belong here (variables TWA_SIGN_IDENTITY
# and TWA_NOTARY_PROFILE).
function(twa_package_macos_pkg name stage root)
  set(made "${twa_packages}/twa-${twa_version}-${name}.pkg")

  twa_run(COMMAND pkgbuild --root "${stage}" --identifier io.github.hv6ert.twa --version "${twa_version}"
                  --install-location /usr/local "${made}"
          WORKING_DIRECTORY "${root}")

  message(STATUS "Package: ${made}")
endfunction()

function(twa_package_dmg name stage root)
  set(made "${twa_packages}/twa-${twa_version}-${name}.dmg")
  set(holder "${root}/dmg")

  file(REMOVE_RECURSE "${holder}")
  file(COPY "${stage}/" DESTINATION "${holder}/twa-${twa_version}")

  twa_run(COMMAND hdiutil create -volname "twa ${twa_version}" -srcfolder "${holder}" -ov -format UDZO "${made}"
          WORKING_DIRECTORY "${root}")

  file(REMOVE_RECURSE "${holder}")

  message(STATUS "Package: ${made}")
endfunction()
