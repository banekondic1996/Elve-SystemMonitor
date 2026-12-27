#!/bin/sh
# Builds dist/Elve-SystemMonitor-x86_64.AppImage.
# Needs: Qt 6.5+ (with private headers), cmake, ninja, a C++17 compiler, wayland dev files, curl.
# Set CMAKE_PREFIX_PATH to the Qt prefix if it is not the system one.
# Build on the oldest distro you want to support (or with a conda-forge toolchain, as the releases are).
set -eu
cd "$(dirname "$0")/.."
ROOT=$PWD
BUILD=${BUILD:-$ROOT/build-appimage}
TOOLS=$BUILD/tools
APPDIR=$BUILD/AppDir
mkdir -p "$TOOLS" "$ROOT/dist"

cmake -S "$ROOT" -B "$BUILD/cmake" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$BUILD/cmake"
rm -rf "$APPDIR"
DESTDIR="$APPDIR" cmake --install "$BUILD/cmake" --strip

base=https://github.com/linuxdeploy
for f in linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage \
         linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage; do
    [ -x "$TOOLS/${f##*/}" ] || { curl -fL -o "$TOOLS/${f##*/}" "$base/$f"; chmod +x "$TOOLS/${f##*/}"; }
done

export APPIMAGE_EXTRACT_AND_RUN=1          # works without FUSE
export QMAKE=${QMAKE:-$(command -v qmake6 || command -v qmake)}
PREFIX=$("$QMAKE" -query QT_INSTALL_PREFIX)
PLUGINS=$("$QMAKE" -query QT_INSTALL_PLUGINS)
export LD_LIBRARY_PATH="$PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export EXTRA_PLATFORM_PLUGINS="libqwayland.so;libqoffscreen.so"

# Wayland shell and decoration plugins are not picked up automatically
extra=""
for d in wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client; do
    [ -d "$PLUGINS/$d" ] || continue
    mkdir -p "$APPDIR/usr/plugins/$d"
    cp "$PLUGINS/$d"/*.so "$APPDIR/usr/plugins/$d/"
    for so in "$APPDIR/usr/plugins/$d"/*.so; do extra="$extra --deploy-deps-only $so"; done
done
# a toolchain newer than the target distro needs its C++ runtime shipped along
for lib in libstdc++.so.6 libgcc_s.so.1; do
    [ -e "$PREFIX/lib/$lib" ] && [ "$PREFIX" != /usr ] && { mkdir -p "$APPDIR/usr/lib"; cp -L "$PREFIX/lib/$lib" "$APPDIR/usr/lib/"; }
done

cd "$BUILD"
# libxkbcommon from another prefix would look for keyboard data there, so use the system one
# shellcheck disable=SC2086
"$TOOLS/linuxdeploy-x86_64.AppImage" --appdir "$APPDIR" $extra --plugin qt \
    --desktop-file "$APPDIR/usr/share/applications/elve-monitor.desktop" \
    --exclude-library "libxkbcommon*"
# the app draws its own theme; these plugins are not needed and are deployed with a broken rpath
rm -rf "$APPDIR/usr/plugins/platformthemes"
rm -f "$APPDIR"/usr/lib/libxkbcommon*           # the system provides both halves (they must match)
rm -rf "$APPDIR/usr/plugins/tls" "$APPDIR/usr/plugins/networkinformation"   # no network requests are made
# drop OpenSSL if nothing left links to it
if ! find "$APPDIR/usr" -type f \( -name '*.so*' -o -name elve-monitor \) ! -name 'libcrypto*' ! -name 'libssl*' \
     -exec objdump -p {} + | grep -qE 'NEEDED +lib(crypto|ssl)\.'; then
    rm -f "$APPDIR"/usr/lib/libcrypto.so* "$APPDIR"/usr/lib/libssl.so*
fi
# prefix libraries often carry debug symbols
find "$APPDIR/usr/lib" "$APPDIR/usr/plugins" -type f -name '*.so*' -exec "${STRIP:-strip}" --strip-unneeded {} +
# Monitors name a process after the file it was started from, so AppRun must not be that file:
# a small script starts the real binary and it shows up as "elve-monitor".
rm -f "$APPDIR/AppRun"
printf '#!/bin/sh\nexec "$(dirname "$(readlink -f "$0")")/usr/bin/elve-monitor" "$@"\n' > "$APPDIR/AppRun"
chmod +x "$APPDIR/AppRun"
NO_STRIP=1 LDAI_OUTPUT="$ROOT/dist/Elve-SystemMonitor-x86_64.AppImage" "$TOOLS/linuxdeploy-x86_64.AppImage" \
    --appdir "$APPDIR" --exclude-library "libxkbcommon*" --output appimage
