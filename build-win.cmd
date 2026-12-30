@echo off
REM build-win.cmd - CoderBox on Windows with MSYS2's CLANG64 environment
REM (Clang and libc++, against MSYS2's cairo, pango, libvips, ...), into
REM cmake-build\bin\CoderBox.exe. package-win.sh then makes dist\ and a zip.
REM
REM CLANG64, because MINGW64 no longer has cairo, pango, libvips or tinyxml2
REM packages, and UCRT64's GCC 16 does not build UltraCanvas yet. CI runs
REM this file (.github\workflows\ci.yml, the app-windows job).
REM
REM Once, in an MSYS2 shell (and git submodule update --init here):
REM   pacman -S --needed git zip mingw-w64-clang-x86_64-clang
REM     mingw-w64-clang-x86_64-cmake mingw-w64-clang-x86_64-ninja
REM     mingw-w64-clang-x86_64-pkgconf mingw-w64-clang-x86_64-cairo
REM     mingw-w64-clang-x86_64-pango mingw-w64-clang-x86_64-harfbuzz
REM     mingw-w64-clang-x86_64-glib2 mingw-w64-clang-x86_64-freetype
REM     mingw-w64-clang-x86_64-tinyxml2 mingw-w64-clang-x86_64-libiconv
REM     mingw-w64-clang-x86_64-zlib mingw-w64-clang-x86_64-libvips
REM     mingw-w64-clang-x86_64-curl-winssl mingw-w64-clang-x86_64-fmt
REM and, for HEIF / AVIF images in package-win.sh's package (without it,
REM it leaves libvips's HEIF module out): mingw-w64-clang-x86_64-libheif
REM
REM Then from cmd with CLANG64 on the PATH:
REM   set PATH=C:\msys64\clang64\bin;%PATH%
REM   build-win.cmd
REM or from the MSYS2 CLANG64 shell: cmd //c build-win.cmd
REM More CMake options after it go to the configure step (a later -D wins):
REM   build-win.cmd -DCMAKE_BUILD_TYPE=Debug
REM It builds CoderBox and what it needs; --all, anywhere among them, builds
REM every target there is - UltraCanvas's demos and tools, the test programs
REM with -DCODERBOX_BUILD_TESTS=ON - as it once did by default:
REM   build-win.cmd --all -DCODERBOX_BUILD_TESTS=ON

setlocal DisableDelayedExpansion
REM --all taken out of the arguments by replacing it in the whole line: cmd
REM splits an argument at "=" when they are walked one by one (shift, for),
REM and -DA=B must reach CMake whole. Passed on with delayed expansion, so a
REM quoted value among them ("C:\a b") is not parsed again; looked for in a
REM copy without its quotes, which an "if" would otherwise trip over.
set "ARGS= %* "
set "TARGET=--target CoderBox"
setlocal EnableDelayedExpansion
set "UNQUOTED=!ARGS:"=!"
if /i not "!UNQUOTED: --all = !"=="!UNQUOTED!" (
    set "TARGET="
    set "ARGS=!ARGS: --all = !"
)

where clang++ >nul 2>nul
if errorlevel 1 (
    echo Error: no clang++ on the PATH - add C:\msys64\clang64\bin, or run this from the MSYS2 CLANG64 shell 1>&2
    exit /b 1
)

REM Clang named: CMake would take another compiler first if one is on the
REM PATH too (a Visual C++ prompt's cl, another MinGW's gcc)
cmake -S "%~dp0." -B "%~dp0cmake-build" -G Ninja -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ !ARGS!
if errorlevel 1 exit /b 1
cmake --build "%~dp0cmake-build" !TARGET! --parallel
if errorlevel 1 exit /b 1
