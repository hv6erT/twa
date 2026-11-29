@echo off
rem Builds twa on Windows: configures with CMake, builds the program (and its trials), runs the
rem trials and makes a zip, as the words after it ask. Run it in "x64 Native Tools Command Prompt
rem for VS 2022" for MSVC, or with MinGW-w64 (g++ 13 or later) on the PATH.
rem
rem   scripts\build.cmd [debug] [tests] [package] [strict] [pdfium [<archive>]] [tal <folder>] [version <text>]
rem
rem   debug     a build for debugging (else a release)
rem   tests     builds twa-test as well and runs it from the sources
rem   package   makes the packages of a release in dist\ (refusing the switches of tal that
rem             weaken security): the zip, the installer when makensis (NSIS 3) is on the PATH,
rem             and SHA256SUMS
rem   strict    the warnings of twa's own code as errors (TWA_WERROR)
rem   pdfium    PDF previews through PDFium (tal-render-pdfium beside twa.exe): fetched by CMake, or
rem             from the archive given after it (pdfium-win-x64.tgz of bblanchon/pdfium-binaries)
rem   tal       another checkout of talcite than external\talcite
rem   version   the version twa says, in place of the project's with the commit of git
rem
rem Needs CMake 3.21 or later and Ninja on the PATH (both come with Visual Studio 2022).
setlocal EnableExtensions EnableDelayedExpansion

set "here=%~dp0.."
for %%I in ("%here%") do set "here=%%~fI"
set "type=Release"
set "tests=OFF"
set "package=0"
set "strict=OFF"
set "pdfium=OFF"
set "archive="
set "tal="
set "version="

:options
if "%~1"=="" goto checked
if /i "%~1"=="debug" (set "type=Debug" & shift & goto options)
if /i "%~1"=="tests" (set "tests=ON" & shift & goto options)
if /i "%~1"=="package" (set "package=1" & shift & goto options)
if /i "%~1"=="strict" (set "strict=ON" & shift & goto options)
if /i "%~1"=="pdfium" (
  set "pdfium=ON"
  if exist "%~2" (set "archive=%~f2" & shift)
  shift
  goto options
)
if /i "%~1"=="tal" (set "tal=%~f2" & shift & shift & goto options)
if /i "%~1"=="version" (set "version=%~2" & shift & shift & goto options)
if /i "%~1"=="help" goto help
echo build.cmd: unknown word %~1 (build.cmd help says them) 1>&2
exit /b 1

:help
for /f "skip=1 tokens=* delims=" %%L in ('findstr /b "rem" "%~f0"') do (
  set "line=%%L"
  echo(!line:~4!
)
exit /b 0

:checked
where cmake >nul 2>nul || (echo build.cmd: CMake is not on the PATH 1>&2 & exit /b 1)
where ninja >nul 2>nul || (echo build.cmd: Ninja is not on the PATH 1>&2 & exit /b 1)

set "compiler="
where cl >nul 2>nul && set "compiler=cl"
if not defined compiler (where g++ >nul 2>nul && set "compiler=g++")
if not defined compiler (echo build.cmd: no compiler: open the x64 Native Tools prompt of VS 2022, or put MinGW-w64 on the PATH 1>&2 & exit /b 1)

if not defined tal if not exist "%here%\external\talcite\CMakeLists.txt" (
  where git >nul 2>nul && if exist "%here%\.git" (
    echo talcite: git submodule update --init
    pushd "%here%" & git submodule update --init & popd
  )
)
if not defined tal if not exist "%here%\external\talcite\CMakeLists.txt" (echo build.cmd: no talcite in external\talcite; give one with tal ^<folder^> 1>&2 & exit /b 1)

set "build=%here%\build\windows-%compiler%-%type%"
set "options=-DCMAKE_BUILD_TYPE=%type% -DTWA_TESTS=%tests% -DTWA_WERROR=%strict% -DCMAKE_CXX_COMPILER=%compiler%"
if defined tal set "options=%options% -DTWA_TAL="%tal%""
if "%pdfium%"=="ON" set "options=%options% -DTAL_PDFIUM=ON"
if defined archive set "options=%options% -DTAL_PDFIUM_ARCHIVE="%archive%""
if defined version set "options=%options% -DTWA_VERSION_TEXT="%version%""
if /i "%compiler%"=="g++" set "options=%options% -DCMAKE_EXE_LINKER_FLAGS=-static"
if "%package%%type%"=="1Release" (set "options=%options% -DTWA_RELEASE=ON") else (set "options=%options% -DTWA_RELEASE=OFF")

echo configure: %build% (%type%, %compiler%)
cmake -S "%here%" -B "%build%" -G Ninja %options% || exit /b 1

echo build: twa
cmake --build "%build%" --target twa || exit /b 1

if "%pdfium%"=="ON" (
  echo build: tal-render-pdfium
  cmake --build "%build%" --target tal-render-pdfium || exit /b 1
)

if "%tests%"=="ON" (
  echo build: twa-test
  cmake --build "%build%" --target twa-test || exit /b 1
  echo trials: twa-test
  pushd "%here%"
  "%build%\twa-test.exe"
  set "failed=!errorlevel!"
  popd
  if not "!failed!"=="0" exit /b !failed!
)

if "%package%"=="1" (
  if not exist "%here%\dist" mkdir "%here%\dist"
  echo package: dist\
  pushd "%build%"
  cpack -C %type% -B "%here%\dist" >nul || (popd & exit /b 1)
  popd
  if exist "%here%\dist\_CPack_Packages" rmdir /s /q "%here%\dist\_CPack_Packages"
  cmake -DBUILD="%build%" -DDIST="%here%\dist" -DSOURCE="%here%" -P "%here%\cmake\package.cmake" || exit /b 1
  dir /b "%here%\dist"
)

echo done: %build%\twa.exe
exit /b 0
