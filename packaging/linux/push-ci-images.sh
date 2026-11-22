#!/usr/bin/env bash
# Builds the six images the GitLab pipeline runs in and pushes them to the project registry.
# The instance runners force a non-root user, so images cannot be built in CI (Kaniko/Docker need root):
# run this from a machine with Docker whenever a Dockerfile in packaging/linux changes, and bump BUILDER_TAG in
# .gitlab-ci.yml when the change must not affect pipelines already using the current tag.
#
#   builder-ubuntu24, builder-ubuntu26, builder-rocky9   from Dockerfile.ubuntu24/.ubuntu26/.rocky9 (compilers, Qt, FFmpeg)
#   test-ubuntu24,    test-ubuntu26,    test-rocky9      from Dockerfile.test-*: clean distro + the package's runtime deps + Xvfb;
#                                      needs both .debs and the .rpm in out/ (run
#                                      build-deb.sh, UBUNTU=26 build-deb.sh and build-rpm.sh first)
#
# Usage: docker login registry.liveu-rnd.com      (once, with your GitLab user and a token with write_registry)
#        packaging/linux/push-ci-images.sh [tag]  (default: BUILDER_TAG from .gitlab-ci.yml)
# Env: REGISTRY_IMAGE (default registry.liveu-rnd.com/cs-tools/strata-player), PLATFORM (default linux/arm64,
#      the architecture of the instance runners), ONLY="builder|test" to push one pair.
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/_common.sh"
ensure_docker
HERE="$REPO/packaging/linux"
TAG=${1:-$(sed -n 's/^  BUILDER_TAG: "\(.*\)"/\1/p' "$REPO/.gitlab-ci.yml")}
[ -n "$TAG" ] || { echo "no tag given and BUILDER_TAG not found in .gitlab-ci.yml" >&2; exit 1; }
IMG=${REGISTRY_IMAGE:-registry.liveu-rnd.com/cs-tools/strata-player}
PLATFORM=${PLATFORM:-linux/arm64}
echo "== pushing $IMG/{builder,test}-*:$TAG for $PLATFORM"

push() {   # name dockerfile context
  docker build --platform "$PLATFORM" -t "$IMG/$1:$TAG" -f "$2" "$3"
  docker push "$IMG/$1:$TAG"
}
if [ "${ONLY:-builder}" = builder ] || [ -z "${ONLY:-}" ]; then
  push builder-ubuntu24 "$HERE/Dockerfile.ubuntu24" "$HERE"
  push builder-ubuntu26 "$HERE/Dockerfile.ubuntu26" "$HERE"
  push builder-rocky9   "$HERE/Dockerfile.rocky9"   "$HERE"
fi
if [ "${ONLY:-test}" = test ] || [ -z "${ONLY:-}" ]; then
  ls "$OUT"/strata-player_*_ubuntu24.04_*.deb "$OUT"/strata-player_*_ubuntu26.04_*.deb "$OUT"/strata-player-*.rpm >/dev/null \
    || { echo "need both .debs and the .rpm in out/: run build-deb.sh, UBUNTU=26 build-deb.sh and build-rpm.sh" >&2; exit 1; }
  push test-ubuntu24 "$HERE/Dockerfile.test-ubuntu24" "$OUT"
  push test-ubuntu26 "$HERE/Dockerfile.test-ubuntu26" "$OUT"
  push test-rocky9   "$HERE/Dockerfile.test-rocky9"   "$OUT"
fi
echo "== done"
