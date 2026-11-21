#!/usr/bin/env bash
# Build + ctest + package the .deb for ubuntu24 inside a container. Output: ./out/
# Options (env): CTEST_EXCLUDE_REGEX=<regex> to skip known-bad tests, CTEST_JOBS=N for parallel ctest, PLATFORM=linux/amd64 to force an architecture (default: native), CLEAN=1 to drop the cached build volume,
#                NO_CACHE=1 to rebuild the image from scratch, LP_NDI_SDK_DIR (path inside container; mount it yourself).
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/_common.sh"
ensure_docker
IMAGE=strata-player-builder-ubuntu24
PLAT=${PLATFORM:+--platform $PLATFORM}
VOL=$IMAGE-build${PLATFORM:+-${PLATFORM//\//-}}
[ -n "${CLEAN:-}" ] && docker volume rm -f "$VOL" >/dev/null
docker build $PLAT ${NO_CACHE:+--no-cache} -t "$IMAGE${PLATFORM:+:${PLATFORM//\//-}}" -f "$REPO/packaging/linux/Dockerfile.ubuntu24" "$REPO/packaging/linux"
docker run --rm $PLAT \
  -v "$REPO":/src:ro -v "$OUT":/out -v "$VOL":/build \
  -e JOBS="${JOBS:-}" -e LP_NDI_SDK_DIR="${LP_NDI_SDK_DIR:-}" -e CTEST_EXCLUDE_REGEX="${CTEST_EXCLUDE_REGEX:-}" -e CTEST_JOBS="${CTEST_JOBS:-}" \
  "$IMAGE${PLATFORM:+:${PLATFORM//\//-}}" bash /src/packaging/linux/inside-build.sh deb
