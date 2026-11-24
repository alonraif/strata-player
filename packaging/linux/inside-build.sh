#!/usr/bin/env bash
# Runs INSIDE a builder container. Usage: inside-build.sh deb|rpm
# Expects: /src (read-only repo), /out (writable output dir). Build tree lives in /build (may be a cached volume).
# CI (no container mounts) overrides the locations with SRC_DIR, OUT_DIR, BUILD_DIR and WORK_DIR.
set -euo pipefail
FMT=${1:?deb|rpm}
JOBS=${JOBS:-$(nproc)}
export QT_QPA_PLATFORM=offscreen
SRC=${SRC_DIR:-/src}; OUT=${OUT_DIR:-/out}; BLD=${BUILD_DIR:-/build}; WRK=${WORK_DIR:-/work}

# Work on a private copy so tests/tools that write into the source tree can't fail on the read-only mount.
rm -rf "$WRK/src" && mkdir -p "$WRK/src"
tar -C "$SRC" --exclude=./build --exclude='./build-*' --exclude=./out --exclude=./.git --exclude=./_build --exclude=./_work -cf - . | tar -C "$WRK/src" -xf -
cd "$WRK/src"

EXTRA=()
case "$FMT" in
  rpm) [ -d /opt/ffmpeg/lib ] && EXTRA+=(-DLP_BUNDLE_FFMPEG_DIR=/opt/ffmpeg) ;;
esac
if [ -n "${LP_NDI_SDK_DIR:-}" ]; then
  EXTRA+=(-DLP_NDI_SDK_DIR="$LP_NDI_SDK_DIR")
  # let the NDI tests load the SDK's own libndi (the package does not bundle it)
  NDI_LIB="$LP_NDI_SDK_DIR/lib/$(uname -m)-linux-gnu"
  [ -z "${NDI_RUNTIME_DIR_V6:-}" ] && [ -d "$NDI_LIB" ] && export NDI_RUNTIME_DIR_V6="$NDI_LIB"
  # NDI discovery on Linux needs a running avahi-daemon, which build containers don't have: point the NDI
  # runtime at this machine by unicast instead (extra IP 127.0.0.1) so the NDI tests find their own sender.
  if [ -z "${NDI_CONFIG_DIR:-}" ] && ! pgrep -x avahi-daemon >/dev/null 2>&1; then
    export NDI_CONFIG_DIR="$WRK/ndi-config"
    mkdir -p "$NDI_CONFIG_DIR"
    printf '{\n  "ndi": {\n    "networks": { "ips": "127.0.0.1", "discovery": "" }\n  }\n}\n' > "$NDI_CONFIG_DIR/ndi-config.v1.json"
  fi
fi

cmake -S . -B "$BLD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DLP_BUILD_GUI=ON -DLP_BUILD_TESTS=ON "${EXTRA[@]}"
cmake --build "$BLD" -j"$JOBS"

echo "=== ctest ==="
# Serial by default: the core tests share /tmp/lp_core_tests for generated media and race under ctest -j
ctest --test-dir "$BLD" --output-junit ctest-junit.xml --output-on-failure ${CTEST_JOBS:+-j$CTEST_JOBS} ${CTEST_EXCLUDE_REGEX:+-E "$CTEST_EXCLUDE_REGEX"}

echo "=== cpack ($FMT) ==="
rm -rf "$BLD/_packages" && mkdir -p "$BLD/_packages"
( cd "$BLD" && cpack -G "${FMT^^}" -B "$BLD/_packages" )
mkdir -p "$OUT"
cp -v "$BLD"/_packages/*."$FMT" "$OUT"/

# Small generated TS used by test-install.sh (built with the builder's ffmpeg)
if command -v ffmpeg >/dev/null; then
  ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 \
    -t 3 -c:v mpeg2video -b:v 2M -c:a mp2 -f mpegts "$OUT"/lp-smoke.ts && ls -l "$OUT"/lp-smoke.ts
fi
ls -l "$OUT"
