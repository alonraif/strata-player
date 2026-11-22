#!/usr/bin/env bash
# Build "Strata Player.app" and package it as out/Strata-Player-<ver>-<arch>.dmg
#
# Env (all optional):
#   BUILD_DIR       default build-macos          SKIP_TESTS=1   skip ctest   CTEST_EXCLUDE_REGEX  ctest -E pattern
#   FFMPEG_PREFIX   default /opt/homebrew/opt/ffmpeg-full
#   APPLE_DEV_ID    "Developer ID Application: LiveU Ltd (TEAMID)"  -> real signing (hardened runtime)
#   APPLE_TEAM_ID   team id for notarytool           NOTARY_PROFILE  keychain profile created with
#                   `xcrun notarytool store-credentials`  (or set APPLE_ID + APPLE_APP_PASSWORD instead)
#   LP_NDI_SDK_DIR  passed through to CMake
# Without APPLE_DEV_ID the bundle is ad-hoc signed (runs locally; Gatekeeper warns on other Macs).
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
cd "$REPO"
VERSION=$(sed -n 's/^project(StrataPlayer VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
ARCH=$(uname -m); [ "$ARCH" = arm64 ] || ARCH=x86_64
BUILD_DIR=${BUILD_DIR:-build-macos}
FFMPEG_PREFIX=${FFMPEG_PREFIX:-/opt/homebrew/opt/ffmpeg-full}
OUT="$REPO/out"; STAGE="$OUT/dmg-stage"; APPNAME="Strata Player.app"
DMG="$OUT/Strata-Player-$VERSION-$ARCH.dmg"
export PATH="/opt/homebrew/bin:/opt/homebrew/opt/qt/bin:$PATH"
export PKG_CONFIG_PATH="$FFMPEG_PREFIX/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
mkdir -p "$OUT"

echo "== configure + build ($VERSION, $ARCH)"
cmake -S . -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release -DLP_BUILD_GUI=ON \
  -DLP_BUILD_TESTS=ON ${LP_NDI_SDK_DIR:+-DLP_NDI_SDK_DIR="$LP_NDI_SDK_DIR"} -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0
cmake --build "$BUILD_DIR"
if [ -z "${SKIP_TESTS:-}" ]; then
  echo "== ctest"
  QT_QPA_PLATFORM=offscreen ctest --test-dir "$BUILD_DIR" --output-on-failure ${CTEST_EXCLUDE_REGEX:+-E "$CTEST_EXCLUDE_REGEX"}
fi

APP_SRC=$(find "$BUILD_DIR" -name "$APPNAME" -maxdepth 4 -type d | head -1)
CLI_SRC=$(find "$BUILD_DIR" -name strata-cli -type f -perm -u+x -not -path '*.dSYM*' | head -1)
[ -d "$APP_SRC" ] || { echo "app bundle not found in $BUILD_DIR" >&2; exit 1; }
[ -f "$CLI_SRC" ] || { echo "strata-cli not found in $BUILD_DIR" >&2; exit 1; }

echo "== stage bundle"
rm -rf "$STAGE"; mkdir -p "$STAGE"
ditto "$APP_SRC" "$STAGE/$APPNAME"
APP="$STAGE/$APPNAME"
cp "$CLI_SRC" "$APP/Contents/MacOS/strata-cli"
mkdir -p "$APP/Contents/Resources"
cp "$HERE/../icons/StrataPlayer.icns" "$APP/Contents/Resources/StrataPlayer.icns"
cp "$REPO/LICENSE-THIRD-PARTY.md" "$APP/Contents/Resources/"
strip -x "$APP/Contents/MacOS/strata-cli" "$APP/Contents/MacOS/Strata Player" 2>/dev/null || true

echo "== macdeployqt"
# Homebrew splits Qt into one keg per module; macdeployqt needs every keg's lib dir to resolve @rpath references
LIBPATHS=(-libpath=/opt/homebrew/lib -libpath="$FFMPEG_PREFIX/lib")
for d in /opt/homebrew/opt/qt*/lib; do LIBPATHS+=(-libpath="$d"); done
macdeployqt "$APP" -always-overwrite "${LIBPATHS[@]}"

echo "== bundle FFmpeg + transitive Homebrew dylibs"
python3 "$HERE/bundle_dylibs.py" bundle "$APP"
python3 "$HERE/bundle_dylibs.py" verify "$APP"

# The bundle can only run on the newest macOS any bundled Homebrew bottle was built for: record that honestly.
MINOS=$(python3 "$HERE/bundle_dylibs.py" minos "$APP")
echo "== minimum macOS required by bundled binaries: $MINOS (set LSMinimumSystemVersion)"
/usr/libexec/PlistBuddy -c "Set :LSMinimumSystemVersion $MINOS" "$APP/Contents/Info.plist"

echo "== codesign"
if [ -n "${APPLE_DEV_ID:-}" ]; then
  SIGN=(--force --timestamp --options runtime -s "$APPLE_DEV_ID")
else
  SIGN=(--force -s -)
fi
# inside-out: every Mach-O file, then frameworks, then the app
find "$APP" -type f \( -name "*.dylib" -o -name "*.so" -o -perm -u+x \) | while read -r f; do
  if file -b "$f" | grep -q "Mach-O"; then codesign "${SIGN[@]}" "$f" >/dev/null; fi
done
find "$APP/Contents/Frameworks" -maxdepth 1 -name "*.framework" -exec codesign "${SIGN[@]}" {} \; 2>/dev/null || true
if [ -n "${APPLE_DEV_ID:-}" ]; then
  codesign "${SIGN[@]}" "$APP"
else
  codesign --force --deep -s - "$APP"
fi
codesign --verify --deep --strict --verbose=1 "$APP"

echo "== create-dmg"
rm -f "$DMG"
DMGSRC="$OUT/dmg-src"; rm -rf "$DMGSRC"; mkdir -p "$DMGSRC"
ditto "$APP" "$DMGSRC/$APPNAME"
mk() { create-dmg --volname "Strata Player $VERSION" --window-pos 200 120 --window-size 620 400 --icon-size 110 \
        --icon "$APPNAME" 160 190 --hide-extension "$APPNAME" --app-drop-link 460 190 "$@" "$DMG" "$DMGSRC"; }
# The Finder-scripted layout needs a GUI session; CI/headless runs skip it (plain DMG with Applications link).
if [ -n "${CI:-}" ] || ! mk; then
  [ -n "${CI:-}" ] || echo "create-dmg Finder layout failed (headless?) - retrying with --skip-jenkins"
  for v in /Volumes/dmg.*; do [ -d "$v" ] && hdiutil detach "$v" -force >/dev/null 2>&1 || true; done
  rm -f "$DMG" "$OUT"/rw.*.dmg; mk --skip-jenkins
fi
rm -f "$OUT"/rw.*.dmg

if [ -n "${APPLE_DEV_ID:-}" ]; then
  codesign --force --timestamp -s "$APPLE_DEV_ID" "$DMG"
  if [ -n "${NOTARY_PROFILE:-}" ]; then
    xcrun notarytool submit "$DMG" --keychain-profile "$NOTARY_PROFILE" --wait
  elif [ -n "${APPLE_ID:-}" ] && [ -n "${APPLE_APP_PASSWORD:-}" ] && [ -n "${APPLE_TEAM_ID:-}" ]; then
    xcrun notarytool submit "$DMG" --apple-id "$APPLE_ID" --password "$APPLE_APP_PASSWORD" --team-id "$APPLE_TEAM_ID" --wait
  else
    echo "APPLE_DEV_ID set but no NOTARY_PROFILE / APPLE_ID+APPLE_APP_PASSWORD+APPLE_TEAM_ID: signed, NOT notarized"
    NO_NOTARY=1
  fi
  [ -n "${NO_NOTARY:-}" ] || xcrun stapler staple "$DMG"
else
  echo "NOTE: ad-hoc signed, not notarized (set APPLE_DEV_ID + NOTARY_PROFILE for distribution)"
fi
rm -rf "$DMGSRC"
ls -lh "$DMG"

if [ -z "${SKIP_DMG_TEST:-}" ]; then "$HERE/test-dmg.sh" "$DMG"; fi
echo "DONE: $DMG"
