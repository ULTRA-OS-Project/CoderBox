#!/bin/bash
# package-win.sh - a standalone Windows distribution of CoderBox: the program,
# every DLL it loads from MSYS2, and UltraCanvas's media and docs - in dist/
# and a zip of it.
#
# Run in the MSYS2 shell CoderBox was built with - CLANG64, as build-win.cmd
# builds it (MINGW64 no longer has cairo, pango, libvips or tinyxml2) - after
# the build:
#   ./package-win.sh [--no-sign] [--build-dir DIR] [package-name.zip]
#     --no-sign        Skip Authenticode signing of CoderBox.exe (SignApp.ps1;
#                      the PFX's password from CODERBOX_SIGN_PFX_PASSWORD)
#     --build-dir DIR  Where CoderBox was built (default: cmake-build)
# Needs zip (pacman -S zip). CI runs it, then starts dist/CoderBox.exe with
# nothing of MSYS2 on the PATH (.github/workflows/ci.yml, app-windows).
#
set -e

DO_SIGN=true
BUILD_DIR="cmake-build"
PACKAGE_ZIP=""
while [ $# -gt 0 ]; do
    case "$1" in
        --no-sign)   DO_SIGN=false; shift ;;
        --build-dir) BUILD_DIR="$2"; shift 2 ;;
        *)           PACKAGE_ZIP="$1"; shift ;;
    esac
done

fail() {
    echo "Error: $*" >&2
    exit 1
}

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$SCRIPT_DIR"

# The MSYS2 environment's own folder: /clang64 in a CLANG64 shell, /ucrt64 in
# UCRT64 (MSYSTEM_PREFIX) - where libvips's modules and ImageMagick's coders
# are. The DLLs themselves come from wherever the program was linked against.
PREFIX="${MSYSTEM_PREFIX:-/clang64}"
[ -d "$PREFIX/bin" ] || fail "no $PREFIX/bin: run this in the MSYS2 shell CoderBox was built with (CLANG64)"
command -v zip >/dev/null || fail "no zip: pacman -S zip"

UC_CHANGELOG="$SCRIPT_DIR/Docs/CHANGELOG.md"
[ -f "$UC_CHANGELOG" ] || fail "changelog not found at $UC_CHANGELOG"
VERSION=$(sed -nE '1s/^#### [0-9-]+ \*([0-9]+\.[0-9]+\.[0-9]+)\*.*/\1/p' "$UC_CHANGELOG")
[ -n "$VERSION" ] || fail "could not parse version from $UC_CHANGELOG (expected '#### YYYY-MM-DD *x.y.z*')"

EXE="$BUILD_DIR/bin/CoderBox.exe"
[ -f "$EXE" ] || fail "no $EXE: build CoderBox first (build-win.cmd)"
SIGN_SCRIPT="$SCRIPT_DIR/SignApp.ps1"
if $DO_SIGN && [ ! -f "$SIGN_SCRIPT" ]; then
    fail "no $SIGN_SCRIPT to sign with: pass --no-sign"
fi

DIST_DIR="dist"
if [ -z "$PACKAGE_ZIP" ]; then
    PACKAGE_ZIP="CoderBox-Windows-$VERSION-x86_64.zip"
fi

rm -rf "$DIST_DIR" "$PACKAGE_ZIP"
mkdir -p "$DIST_DIR"

# The program and the DLLs the build made (UltraCanvas's shared parts) - not
# the test programs a build with CODERBOX_BUILD_TESTS puts next to it
cp "$EXE" "$DIST_DIR/"
for dll in "$BUILD_DIR"/bin/*.dll "$BUILD_DIR"/lib/*.dll; do
    if [ -f "$dll" ]; then cp "$dll" "$DIST_DIR/"; fi
done
echo "Copied CoderBox.exe"

if $DO_SIGN; then
    powershell -ExecutionPolicy Bypass -File "$(cygpath -w "$SIGN_SCRIPT")" -Mode Sign \
        -ExePath "$(cygpath -w "$DIST_DIR/CoderBox.exe")"
else
    echo "Skipping code signing (--no-sign)"
fi

# The DLLs a program or DLL loads that are not Windows's own, copied into
# dist/; one it needs that is nowhere ends the packaging
# The DLLs an ldd listing names as not found, but Windows's own API sets
# (api-ms-win-*, ext-ms-*): ldd lists those as not found too once anything
# else is missing, and the package never has them
missing_dlls() {
    echo "$1" | sed -n 's/^[[:space:]]*\([^[:space:]]*\) => not found.*$/\1/p' | grep -Eiv '^(api|ext)-ms-' || true
}

copy_dependencies() {
    local file="$1" listing missing dll name
    listing=$(ldd "$file" 2>&1) || true
    missing=$(missing_dlls "$listing")
    if [ -n "$missing" ]; then
        echo "$missing" | sed 's/^/  not found: /' >&2
        fail "$(basename "$file") needs DLLs that are not there"
    fi
    # "name.dll => /clang64/bin/name.dll (0x...)": the path, spaces and all
    while IFS= read -r dll; do
        name=$(basename "$dll")
        if [ -f "$dll" ] && [ ! -f "$DIST_DIR/$name" ]; then
            cp "$dll" "$DIST_DIR/"
            echo "  $name"
        fi
    done < <(echo "$listing" | sed -n 's/^.* => \(.*\) (0x[0-9a-fA-F]*)$/\1/p' | grep -iv '^/c/windows/' | sort -u)
}

echo ""
echo "Collecting DLLs..."
copy_dependencies "$DIST_DIR/CoderBox.exe"

# A module a library loads when it is there (libvips's, ImageMagick's): put
# in the package with what it needs, or - when that is not installed - left
# out, naming the MSYS2 package that has it; the package then reads no file
# of that kind, as libvips without the module does
PACKAGE_PREFIX=${MINGW_PACKAGE_PREFIX:-mingw-w64-clang-x86_64}
copy_optional() {   # module, folder in the package, MSYS2 package it needs
    local module="$1" dest="$2" package="$3" missing
    [ -f "$module" ] || return 1
    missing=$(missing_dlls "$(ldd "$module" 2>&1 || true)")
    if [ -n "$missing" ]; then
        echo "  left out $(basename "$module"): no $(echo $missing) - install $PACKAGE_PREFIX-$package to include it"
        return 1
    fi
    mkdir -p "$dest"
    cp "$module" "$dest/"
    echo "  $(basename "$module")"
}

# libvips modules: vips-heif (HEIF / AVIF, libheif), vips-magick (the
# formats ImageMagick reads, BMP among them)
VIPS_MODULE_DIR=$(ls -d "$PREFIX"/lib/vips-modules-* 2>/dev/null | head -1)
HEIF_MODULE=no
if [ -d "$VIPS_MODULE_DIR" ]; then
    VIPS_MOD_DEST="$DIST_DIR/lib/$(basename "$VIPS_MODULE_DIR")"
    copy_optional "$VIPS_MODULE_DIR/vips-heif.dll" "$VIPS_MOD_DEST" libheif && HEIF_MODULE=yes
    copy_optional "$VIPS_MODULE_DIR/vips-magick.dll" "$VIPS_MOD_DEST" imagemagick || true
fi

# libheif's codec plugins (AOM for AVIF, x265 for HEIC, ...), for its module
if [ "$HEIF_MODULE" = yes ] && [ -d "$PREFIX/lib/libheif" ]; then
    mkdir -p "$DIST_DIR/lib/libheif"
    cp "$PREFIX"/lib/libheif/*.dll "$DIST_DIR/lib/libheif/" 2>/dev/null || true
    echo "  Copied libheif codec plugins"
fi

# ImageMagick's BMP coder module and its configuration
cp "$PREFIX"/bin/libMagickCore*.dll "$DIST_DIR/" 2>/dev/null || true
IM_LIB_DIR=$(ls -d "$PREFIX"/lib/ImageMagick-* 2>/dev/null | head -1)
if [ -d "$IM_LIB_DIR" ]; then
    IM_BASENAME=$(basename "$IM_LIB_DIR")
    CODERS_DEST="$DIST_DIR/lib/$IM_BASENAME/modules-Q16HDRI/coders"
    mkdir -p "$CODERS_DEST"
    cp "$IM_LIB_DIR/modules-Q16HDRI/coders/bmp.dll" "$CODERS_DEST/" 2>/dev/null || true
    cp "$IM_LIB_DIR/modules-Q16HDRI/coders/bmp.la"  "$CODERS_DEST/" 2>/dev/null || true
    if [ -d "$IM_LIB_DIR/config-Q16HDRI" ]; then
        cp -r "$IM_LIB_DIR/config-Q16HDRI" "$DIST_DIR/lib/$IM_BASENAME/"
    fi
    echo "  Copied ImageMagick BMP coder from $IM_BASENAME"
fi
IM_ETC_DIR=$(ls -d "$PREFIX"/etc/ImageMagick-* 2>/dev/null | head -1)
if [ -d "$IM_ETC_DIR" ]; then
    mkdir -p "$DIST_DIR/etc/$(basename "$IM_ETC_DIR")"
    cp "$IM_ETC_DIR"/*.xml "$DIST_DIR/etc/$(basename "$IM_ETC_DIR")/"
    echo "  Copied ImageMagick config XMLs"
fi

# What the DLLs copied so far need in turn - the modules in lib/ too
while IFS= read -r dll; do
    copy_dependencies "$dll"
done < <(find "$DIST_DIR" -name '*.dll')

# CoderBox's Resources first: UltraCanvas's docs and media, and CoderBox's
# docs, go over a file of the same name there
cp -r Resources "$DIST_DIR"
mkdir -p "$DIST_DIR/Resources/UltraCanvas"
cp -r UltraCanvas/Docs "$DIST_DIR/Resources/UltraCanvas"
cp -r UltraCanvas/media "$DIST_DIR/Resources"
cp -r Docs "$DIST_DIR/Resources"

(cd "$DIST_DIR" && zip -qr "../$PACKAGE_ZIP" .)
echo ""
TOTAL_DLLS=$(find "$DIST_DIR" -name '*.dll' | wc -l)
echo "=== Package complete ==="
echo "  Files: CoderBox.exe + $TOTAL_DLLS DLLs (from $PREFIX)"
echo "  Location: $DIST_DIR/, $PACKAGE_ZIP"
