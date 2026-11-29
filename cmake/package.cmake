# What comes after the package of cpack, the same on every system (cmake -P, so that no shell of one
# system is needed): from the zip of Windows the installer (packaging/twa.nsi, when makensis is
# there, or always with INSTALLER), from the tarball of Linux the AppImage (with APPIMAGETOOL, the
# path of appimagetool, and APPIMAGERUNTIME, the runtime it puts in front: given, so that nothing
# is fetched while a package is made), and SHA256SUMS of every package in the folder.
#
#   cmake -DBUILD=<build> -DDIST=<dist> -DSOURCE=<twa> [-DINSTALLER=ON]
#         [-DAPPIMAGETOOL=<file> -DAPPIMAGERUNTIME=<file>] -P cmake/package.cmake
cmake_minimum_required(VERSION 3.21)

foreach(wanted BUILD DIST SOURCE)
  if(NOT DEFINED ${wanted})
    message(FATAL_ERROR "package.cmake: give -D${wanted}=<folder>")
  endif()
endforeach()

file(READ "${BUILD}/version.txt" version)
string(STRIP "${version}" version)
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" numbers "${version}")
file(GLOB zips "${DIST}/twa-${version}-windows-*.zip")
file(GLOB tarballs "${DIST}/twa-${version}-linux-*.tar.gz")
set(staging "${BUILD}/staging")

# The installer of Windows: the files of the zip put aside and made into twa-<version>-<system>-
# setup.exe beside it.
foreach(zip IN LISTS zips)
  find_program(makensis makensis)

  if(NOT makensis)
    if(INSTALLER)
      message(FATAL_ERROR "package.cmake: no makensis for the installer (NSIS 3)")
    endif()

    message(STATUS "package: no makensis, no installer")
    continue()
  endif()

  get_filename_component(stem "${zip}" NAME_WLE)
  file(REMOVE_RECURSE "${staging}")
  file(MAKE_DIRECTORY "${staging}")
  file(ARCHIVE_EXTRACT INPUT "${zip}" DESTINATION "${staging}")
  file(TO_NATIVE_PATH "${staging}/${stem}" stage)
  set(out "${DIST}/${stem}-setup.exe")

  execute_process(COMMAND "${makensis}" -V2 "-DSTAGE=${stage}" "-DVERSION=${version}" "-DNUMBERS=${numbers}.0" "-DOUT=${out}" "${SOURCE}/packaging/twa.nsi"
                  RESULT_VARIABLE failed)

  if(failed)
    message(FATAL_ERROR "package.cmake: makensis failed")
  endif()

  message(STATUS "package: ${out}")
endforeach()

# The AppImage of Linux: the files of the tarball under usr of an AppDir, the entry of the desktop
# and the icon at its top, AppRun leading to twa; made by appimagetool into
# twa-<version>-<machine>.AppImage beside the tarball.
foreach(tarball IN LISTS tarballs)
  if(NOT APPIMAGETOOL)
    continue()
  endif()

  if(NOT APPIMAGERUNTIME OR NOT EXISTS "${APPIMAGERUNTIME}")
    message(FATAL_ERROR "package.cmake: give the runtime of the AppImage, -DAPPIMAGERUNTIME=<file>")
  endif()

  get_filename_component(name "${tarball}" NAME)
  string(REGEX REPLACE "\\.tar\\.gz$" "" stem "${name}")
  string(REGEX MATCH "[^-]+$" machine "${stem}")
  set(appdir "${staging}/twa.AppDir")

  file(REMOVE_RECURSE "${staging}")
  file(MAKE_DIRECTORY "${staging}")
  file(ARCHIVE_EXTRACT INPUT "${tarball}" DESTINATION "${staging}")
  file(RENAME "${staging}/${stem}" "${appdir}.usr")
  file(MAKE_DIRECTORY "${appdir}")
  file(RENAME "${appdir}.usr" "${appdir}/usr")
  file(COPY_FILE "${SOURCE}/packaging/twa.desktop" "${appdir}/twa.desktop")
  file(COPY_FILE "${SOURCE}/images/twa.png" "${appdir}/twa.png")
  file(WRITE "${appdir}/AppRun" "#!/bin/sh\nhere=\$(dirname \"\$(readlink -f \"\$0\")\")\nexec \"\$here/usr/bin/twa\" \"\$@\"\n")
  file(CHMOD "${appdir}/AppRun" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
  set(out "${DIST}/twa-${version}-${machine}.AppImage")

  execute_process(COMMAND "${CMAKE_COMMAND}" -E env ARCH=${machine} APPIMAGE_EXTRACT_AND_RUN=1 "${APPIMAGETOOL}" --no-appstream --runtime-file "${APPIMAGERUNTIME}" "${appdir}" "${out}" RESULT_VARIABLE failed OUTPUT_QUIET)

  if(failed)
    message(FATAL_ERROR "package.cmake: appimagetool failed")
  endif()

  message(STATUS "package: ${out}")
endforeach()

file(REMOVE_RECURSE "${staging}")

# The sums of every package in the folder, as sha256sum writes and checks them.
file(GLOB made "${DIST}/twa-${version}-*")
set(sums "")

foreach(one IN LISTS made)
  file(SHA256 "${one}" sum)
  get_filename_component(name "${one}" NAME)
  string(APPEND sums "${sum}  ${name}\n")
endforeach()

file(WRITE "${DIST}/SHA256SUMS" "${sums}")
message(STATUS "package: ${DIST}/SHA256SUMS")
