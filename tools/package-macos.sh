#!/bin/bash
# Release package for macOS (Apple Silicon): SpanTui.app with Qt and the QML
# imports bundled, ad-hoc signed (not notarized), started headless once, then
# zipped as SpanTui-<version>-macos-arm64.zip. CI runs it on every push to
# master and publishes the zip with the Windows packages.
# Usage: tools/package-macos.sh --qt <Qt prefix> --ghostty <aarch64-macos libghostty-vt.a>
#            [--build <dir>] [--out <dir>]
# Prints PACKAGE_OK <zip> (exit 0) or PACKAGE_FAIL: <reason> (exit 1).
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
qt=
ghostty=
build=$root/target/build-package-macos
out=
while [ $# -gt 0 ]; do
  case $1 in
    --qt) qt=$2; shift 2 ;;
    --ghostty) ghostty=$2; shift 2 ;;
    --build) build=$2; shift 2 ;;
    --out) out=$2; shift 2 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

die() { echo "PACKAGE_FAIL: $*" >&2; exit 1; }
[ -x "$qt/bin/qmake" ] || die "--qt must name a Qt prefix with bin/qmake"
[ -f "$ghostty" ] || die "--ghostty must name the aarch64-macos libghostty-vt.a"
version=$(sed -nE 's/^project\(SpanTui VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "$root/CMakeLists.txt")
[ -n "$version" ] || die "no project(SpanTui VERSION X.Y.Z) in CMakeLists.txt"
out=${out:-$root/target/release/$version/macos-arm64}
work=$root/.dev/tmp/package-macos
app=$out/SpanTui.app
zip=$out/SpanTui-$version-macos-arm64.zip

# Qt tools in a non-UTF-8 locale print warnings that macdeployqt cannot tell
# from qmlimportscanner's output, and it then skips the QML imports.
if [ "$(locale charmap 2>/dev/null)" != UTF-8 ]; then export LC_ALL=en_US.UTF-8; fi

# Homebrew and the Qt installer lay Qt out differently; qmake knows both.
query() { "$qt/bin/qmake" -query "$1"; }
qt_bins=$(query QT_INSTALL_BINS)
qt_plugins=$(query QT_INSTALL_PLUGINS)
qt_libexecs=$(query QT_INSTALL_LIBEXECS)
qt_qml=$(query QT_INSTALL_QML)

# Unset, the deployment target is the build machine's macOS and older ones
# refuse the app; Qt's own floor is the oldest macOS it runs on anyway.
minos() { otool -l "$1" | awk '/LC_BUILD_VERSION/ { b = 1 } b && $1 == "minos" { print $2; exit }'; }
min_macos=$(minos "$(query QT_INSTALL_LIBS)/QtCore.framework/QtCore")
[ -n "$min_macos" ] || die "cannot read the minimum macOS of QtCore"

cmake -S "$root" -B "$build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$qt" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$min_macos" \
  -DCMAKE_EXE_LINKER_FLAGS=-Wl,-dead_strip \
  -DSPANTUI_LIBGHOSTTY_VT_LIBRARY="$ghostty" \
  -DSPANTUI_OUTPUT_NAME=SpanTui
cmake --build "$build" --target SpanTui

rm -rf "$out" "$work"
mkdir -p "$out" "$work"
ditto "$build/SpanTui.app" "$app"
# The build tree's qt.conf points QML imports at the build tree.
rm -f "$app/Contents/Resources/qt.conf"

# The brand SVG as the bundle icon: Quick Look renders it, iconutil packs it.
qlmanage -t -s 1024 -o "$work" "$root/assets/brand/spantui.svg" >/dev/null 2>&1 || true
png=$work/spantui.svg.png
[ -f "$png" ] || die "Quick Look could not render assets/brand/spantui.svg"
iconset=$work/SpanTui.iconset
mkdir -p "$iconset"
for size in 16 32 128 256 512; do
  sips -z $size $size "$png" --out "$iconset/icon_${size}x${size}.png" >/dev/null
  sips -z $((size * 2)) $((size * 2)) "$png" --out "$iconset/icon_${size}x${size}@2x.png" >/dev/null
done
iconutil -c icns "$iconset" -o "$app/Contents/Resources/SpanTui.icns"
# CMake writes Info.plist read-only, from Qt's template with an empty icon key.
chmod u+w "$app/Contents/Info.plist"
/usr/libexec/PlistBuddy -c 'Set :CFBundleIconFile SpanTui' "$app/Contents/Info.plist"
/usr/libexec/PlistBuddy -c 'Delete :LSMinimumSystemVersion' "$app/Contents/Info.plist" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :LSMinimumSystemVersion string $min_macos" "$app/Contents/Info.plist"
[ "$(minos "$app/Contents/MacOS/SpanTui")" = "$min_macos" ] || die "SpanTui was not built for macOS $min_macos"

# The offscreen platform lets the smoke run below start without a display.
# The build stamp is not Mach-O, which macdeployqt reports as an otool error.
offscreen=$app/Contents/PlugIns/platforms/libqoffscreen.dylib
mkdir -p "$(dirname "$offscreen")"
cp "$qt_plugins/platforms/libqoffscreen.dylib" "$offscreen"
chmod u+w "$offscreen"
mv "$app/Contents/MacOS/spantui-build.json" "$work/spantui-build.json"
"$qt_bins/macdeployqt" "$app" -qmldir="$root/qml" -executable="$offscreen" -always-overwrite
mv "$work/spantui-build.json" "$app/Contents/MacOS/spantui-build.json"
grep -q "\"version\": *\"$version\"" "$app/Contents/MacOS/spantui-build.json" ||
  die "spantui-build.json does not say version $version"

"$qt_libexecs/qmlimportscanner" -rootPath "$root/qml" -importPath "$qt_qml" > "$work/qml-imports.json"
python3 -I "$root/tools/prune_macos_bundle.py" "$app" "$work/qml-imports.json"

codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"

# Headless on a throwaway data root: it has to stay up and load every module.
smoke=$work/smoke
mkdir -p "$smoke"
QT_QPA_PLATFORM=offscreen "$app/Contents/MacOS/SpanTui" --data-dir "$smoke" --isolated-workspace \
  > "$smoke/output.log" 2>&1 &
pid=$!
sleep 5
if ! kill -0 "$pid" 2>/dev/null; then
  tail -40 "$smoke/output.log" >&2
  die "the packaged app exited during the smoke run"
fi
kill "$pid"
wait "$pid" 2>/dev/null || true
if grep -E 'is not installed|Cannot load library|could not be loaded' "$smoke/output.log" >&2; then
  die "the packaged app is missing a module or library"
fi

# The offscreen platform served the smoke run only; prune again for what it alone needed.
rm "$offscreen"
python3 -I "$root/tools/prune_macos_bundle.py" "$app" "$work/qml-imports.json"
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"

ditto -c -k --sequesterRsrc --keepParent "$app" "$zip"
echo "macOS $min_macos or later"
echo "PACKAGE_OK $zip"
