@echo off
rem Moves talcite in external\talcite to the newest commit of a branch of talcite on GitHub, and
rem records it in twa as the commit twa is built with (a commit of its own, only when it changed).
rem Stops, changing nothing, when the checkout of talcite has changes of its own or twa has the pin
rem changed already but not committed.
rem
rem   scripts\update-tal.cmd [branch]
rem
rem   branch   the branch of talcite to follow (else the one .gitmodules names, else main)
rem
rem Needs git on the PATH and the network to reach GitHub.
setlocal EnableExtensions

set "here=%~dp0.."
for %%I in ("%here%") do set "here=%%~fI"
set "module=external/talcite"

if not "%~2"=="" (
  echo update-tal.cmd: give at most a branch 1>&2
  exit /b 1
)

cd /d "%here%" || exit /b 1

where git >nul 2>nul || (
  echo update-tal.cmd: git is not installed 1>&2
  exit /b 1
)

set "branch=%~1"
if "%branch%"=="" for /f "delims=" %%B in ('git config -f .gitmodules --get "submodule.%module%.branch" 2^>nul') do set "branch=%%B"
if "%branch%"=="" set "branch=main"

git diff --cached --quiet -- "%module%" || (
  echo update-tal.cmd: the pin of %module% is changed already and not committed 1>&2
  exit /b 1
)

git submodule update --init -- "%module%" || exit /b 1

set "dirty="
for /f "delims=" %%L in ('git -C "%module%" status --porcelain') do set "dirty=1"
if defined dirty (
  echo update-tal.cmd: %module% has changes of its own; commit or put them away first 1>&2
  exit /b 1
)

for /f %%H in ('git -C "%module%" rev-parse HEAD') do set "before=%%H"
git -C "%module%" fetch origin "%branch%" || exit /b 1
git -C "%module%" checkout -q --detach FETCH_HEAD || exit /b 1
for /f %%H in ('git -C "%module%" rev-parse HEAD') do set "after=%%H"

if "%before%"=="%after%" (
  for /f "delims=" %%L in ('git -C "%module%" log --oneline -1') do echo talcite stays at %%L ^(%branch%^)
  exit /b 0
)

for /f %%H in ('git -C "%module%" rev-parse --short HEAD') do set "short=%%H"
git add -- "%module%" || exit /b 1
git commit -q -m "talcite: %short% of %branch%" -- "%module%" || exit /b 1
for /f "delims=" %%L in ('git -C "%module%" log --oneline -1') do echo talcite moved to %%L ^(%branch%^)
for /f "delims=" %%L in ('git log --oneline -1') do echo recorded in %%L
