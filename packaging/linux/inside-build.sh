#!/usr/bin/env bash
# Runs INSIDE a builder container. Usage: inside-build.sh deb|rpm
# Expects: /src (read-only repo), /out (writable output dir). Build tree lives in /build (may be a cached volume).
set -euo pipefail
FMT=${1:?deb|rpm}
JOBS=${JOBS:-$(nproc)}
export QT_QPA_PLATFORM=offscreen

# Work on a private copy so tests/tools that write into the source tree can't fail on the read-only mount.
rm -rf /work/src && mkdir -p /work/src
tar -C /src --exclude=./build --exclude='./build-*' --exclude=./out --exclude=./.git -cf - . | tar -C /work/src -xf -
cd /work/src

EXTRA=()
case "$FMT" in
  rpm) [ -d /opt/ffmpeg/lib ] && EXTRA+=(-DLP_BUNDLE_FFMPEG_DIR=/opt/ffmpeg) ;;
esac
[ -n "${LP_NDI_SDK_DIR:-}" ] && EXTRA+=(-DLP_NDI_SDK_DIR="$LP_NDI_SDK_DIR")

cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release -DLP_BUILD_GUI=ON -DLP_BUILD_TESTS=ON "${EXTRA[@]}"
cmake --build /build -j"$JOBS"

echo "=== ctest ==="
# Serial by default: the core tests share /tmp/lp_core_tests for generated media and race under ctest -j
ctest --test-dir /build --output-on-failure ${CTEST_JOBS:+-j$CTEST_JOBS} ${CTEST_EXCLUDE_REGEX:+-E "$CTEST_EXCLUDE_REGEX"}

echo "=== cpack ($FMT) ==="
rm -rf /build/_packages && mkdir -p /build/_packages
( cd /build && cpack -G "${FMT^^}" -B /build/_packages )
mkdir -p /out
cp -v /build/_packages/*."$FMT" /out/

# Small generated TS used by test-install.sh (built with the builder's ffmpeg)
if command -v ffmpeg >/dev/null; then
  ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 \
    -t 3 -c:v mpeg2video -b:v 2M -c:a mp2 -f mpegts /out/lp-smoke.ts && ls -l /out/lp-smoke.ts
fi
ls -l /out
