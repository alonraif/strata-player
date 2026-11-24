#!/usr/bin/env bash
# Build + ctest + package the .rpm for rocky9 inside a container. Output: ./out/
# Options (env): CTEST_EXCLUDE_REGEX=<regex> to skip known-bad tests, CTEST_JOBS=N for parallel ctest, PLATFORM=linux/amd64 to force an architecture (default: native), CLEAN=1 to drop the cached build volume,
#                NO_CACHE=1 to rebuild the image from scratch, LP_NDI_SDK_DIR (path inside container; mount it yourself),
#                LP_NDI_SDK_HOST=<host dir of an extracted "NDI SDK for Linux"> (mounted read-only at /ndi and used as LP_NDI_SDK_DIR).
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/_common.sh"
ensure_docker
IMAGE=strata-player-builder-rocky9
PLAT=${PLATFORM:+--platform $PLATFORM}
VOL=$IMAGE-build${PLATFORM:+-${PLATFORM//\//-}}
[ -n "${CLEAN:-}" ] && docker volume rm -f "$VOL" >/dev/null
docker build $PLAT ${NO_CACHE:+--no-cache} -t "$IMAGE${PLATFORM:+:${PLATFORM//\//-}}" -f "$REPO/packaging/linux/Dockerfile.rocky9" "$REPO/packaging/linux"
NDI_MOUNT=()
if [ -n "${LP_NDI_SDK_HOST:-}" ]; then NDI_MOUNT=(-v "$LP_NDI_SDK_HOST":/ndi:ro); LP_NDI_SDK_DIR=/ndi; fi
docker run --rm $PLAT ${NDI_MOUNT[@]+"${NDI_MOUNT[@]}"} \
  -v "$REPO":/src:ro -v "$OUT":/out -v "$VOL":/build \
  -e JOBS="${JOBS:-}" -e LP_NDI_SDK_DIR="${LP_NDI_SDK_DIR:-}" -e CTEST_EXCLUDE_REGEX="${CTEST_EXCLUDE_REGEX:-}" -e CTEST_JOBS="${CTEST_JOBS:-}" \
  "$IMAGE${PLATFORM:+:${PLATFORM//\//-}}" bash /src/packaging/linux/inside-build.sh rpm
