#!/usr/bin/env bash
# Install the package from ./out/ into a FRESH base container and smoke test it.
# Usage: test-install.sh deb|rpm      (PLATFORM=linux/amd64 to force arch, UBUNTU=24|26 picks the .deb release, default 24)
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/_common.sh"
FMT=${1:?deb|rpm}
ensure_docker
PLAT=${PLATFORM:+--platform $PLATFORM}
case "$FMT" in
  deb) BASE=ubuntu:${UBUNTU:-24}.04 ;;
  rpm) BASE=rockylinux:9 ;;
  *) echo "usage: $0 deb|rpm" >&2; exit 2 ;;
esac
ls "$OUT"/*."$FMT" >/dev/null || { echo "no .$FMT in $OUT (run build-$FMT.sh first)" >&2; exit 1; }
[ -f "$OUT/lp-smoke.ts" ] || { echo "missing $OUT/lp-smoke.ts" >&2; exit 1; }

docker run --rm $PLAT -e LP_SKIP_GUI_TEST="${LP_SKIP_GUI_TEST:-}" -v "$OUT":/out:ro -v "$REPO/packaging/linux":/scripts:ro "$BASE" \
  bash /scripts/inside-test-install.sh "$FMT" /out
