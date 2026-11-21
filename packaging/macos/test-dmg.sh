#!/usr/bin/env bash
# Mount a DMG, smoke test the bundled app + CLI from the mounted volume, detach.
set -euo pipefail
DMG=${1:?usage: test-dmg.sh path.dmg}
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
MNT=$(mktemp -d /tmp/lpdmg.XXXXXX)
cleanup() { hdiutil detach "$MNT" -force >/dev/null 2>&1 || true; rmdir "$MNT" 2>/dev/null || true; rm -f "${SMOKE:-}" "${SHOT:-}"; }
trap cleanup EXIT
hdiutil attach "$DMG" -nobrowse -readonly -mountpoint "$MNT" >/dev/null
APP="$MNT/Strata Player.app"
ls -l "$MNT"
[ -L "$MNT/Applications" ] || { echo "no Applications symlink" >&2; exit 1; }
CLI="$APP/Contents/MacOS/strata-cli"
echo "== strata-cli --version (from DMG)"; "$CLI" --version
echo "== dylib check on mounted app"; python3 "$(dirname "${BASH_SOURCE[0]}")/bundle_dylibs.py" verify "$APP"
echo "== otool: no /opt/homebrew refs"
! otool -L "$CLI" "$APP/Contents/MacOS/Strata Player" | grep -E "/opt/homebrew|/usr/local"

# Copy to a scratch dir with a different path to prove it is relocatable and not using Homebrew
SMOKE=$(mktemp /tmp/lp-smoke.XXXXXX.ts)
FF=${FFMPEG_PREFIX:-/opt/homebrew/opt/ffmpeg-full}/bin/ffmpeg; [ -x "$FF" ] || FF=ffmpeg
"$FF" -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440 -t 3 \
  -c:v mpeg2video -c:a mp2 -f mpegts "$SMOKE"
echo "== strata-cli --probe"; "$CLI" --probe "$SMOKE" | head -20

BIN="$APP/Contents/MacOS/Strata Player"
if grep -qa screenshot "$BIN"; then
  SHOT=$(mktemp /tmp/lp-shot.XXXXXX.png)
  echo "== GUI screenshot from DMG"
  LIBLOG=$(mktemp /tmp/lp-libs.XXXXXX)
  DYLD_PRINT_LIBRARIES=1 "$BIN" --screenshot "$SHOT" --quit-after 3 "$SMOKE" 2>"$LIBLOG" || { tail -20 "$LIBLOG"; exit 1; }
  if grep -E "dyld.*(/opt/homebrew|/usr/local)" "$LIBLOG"; then echo "app loaded Homebrew libraries!" >&2; exit 1; fi
  rm -f "$LIBLOG"
  [ -s "$SHOT" ] || { echo "no screenshot produced" >&2; exit 1; }
  ls -l "$SHOT"
else
  echo "== GUI: --screenshot not available yet; launching for 4s and checking it stays alive"
  "$BIN" "$SMOKE" & PID=$!
  sleep 4
  if kill -0 $PID 2>/dev/null; then echo "app alive after 4s"; kill $PID; wait $PID 2>/dev/null || true; else wait $PID; echo "app exited early: rc=$?" >&2; exit 1; fi
fi
echo "DMG TEST OK"
