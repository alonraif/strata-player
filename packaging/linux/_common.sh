# shared helpers for packaging/linux scripts (sourced)
export PATH="$PATH:/Applications/Docker.app/Contents/Resources/bin"
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$REPO/out"
mkdir -p "$OUT"
ensure_docker() {
  if ! docker info >/dev/null 2>&1; then
    if [ "$(uname)" = Darwin ]; then open -a Docker; fi
    for _ in $(seq 1 60); do docker info >/dev/null 2>&1 && break; sleep 3; done
    docker info >/dev/null 2>&1 || { echo "Docker daemon is not available" >&2; exit 1; }
  fi
}
