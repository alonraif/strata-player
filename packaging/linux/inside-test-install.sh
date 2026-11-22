#!/usr/bin/env bash
# Smoke tests the package from <out-dir> on THIS Ubuntu 24.04 / 26.04 / Rocky 9 system (the .deb built for this release).
# Usage: inside-test-install.sh deb|rpm [out-dir]   (default out-dir: /out)
#
# As root (test-install.sh, a fresh distro container): installs the package with apt/dnf, which also pulls its
# dependencies and the test-only tools (Xvfb, Mesa), then tests the installed files.
# As non-root (GitLab: the instance runners force a non-root user): nothing can be installed, so the job runs in
# a CI test image that already has the runtime dependencies and Xvfb (see Dockerfile.test-*). The script then
#   - checks that the package's dependencies resolve from the distro repositories (apt-get -s / dnf repoquery),
#   - unpacks the package into a temporary root (the install is relocatable: RPATH $ORIGIN/../lib),
#   - runs the same file, ldd, --probe and --screenshot checks on the unpacked tree.
set -euo pipefail
FMT=${1:?deb|rpm}
OUT=${2:-/out}
export QT_QPA_PLATFORM=offscreen
ARCH_DEB=$(dpkg --print-architecture 2>/dev/null || true)
case "$FMT" in
  deb) PKG=$(ls "$OUT"/strata-player_*_"$(. /etc/os-release; echo "$ID$VERSION_ID")"_"$ARCH_DEB".deb | head -1) ;;
  rpm) PKG=$(ls "$OUT"/strata-player-*."$(uname -m)".rpm | head -1) ;;
  *) echo "usage: $0 deb|rpm [out-dir]" >&2; exit 2 ;;
esac
[ "$(id -u)" = 0 ] && MODE=install || MODE=unpacked
echo "=== $(. /etc/os-release; echo $PRETTY_NAME) $(uname -m), $MODE test of $(basename "$PKG") ==="

if [ $MODE = install ]; then
  P=""
  if [ $FMT = deb ]; then
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    apt-get install -y -qq "$PKG" >/dev/null
    dpkg -s strata-player | grep -E "^(Version|Depends)"
  else
    dnf -y -q install epel-release >/dev/null
    dnf -y -q config-manager --set-enabled crb 2>/dev/null || dnf -y -q install dnf-plugins-core >/dev/null
    dnf -y -q install "$PKG" >/dev/null
    rpm -qi strata-player | grep -E "^(Version|Architecture|Size)"
  fi
else
  [ -w "${HOME:-/nonexistent}" ] || export HOME=/tmp     # arbitrary runner UIDs may have no writable home
  P=$(mktemp -d)
  echo "=== dependencies resolve from the distro repositories ==="
  if [ $FMT = deb ]; then
    dpkg-deb -f "$PKG" Version Depends
    apt-get -s -o Debug::NoLocking=1 install "$PKG" > /tmp/apt-sim.log 2>&1 || { cat /tmp/apt-sim.log; exit 1; }
    grep -q '^Inst strata-player' /tmp/apt-sim.log || { cat /tmp/apt-sim.log; echo "apt would not install the package"; exit 1; }
    echo "apt-get -s OK"
    dpkg-deb -x "$PKG" "$P"
  else
    rpm -qip "$PKG" 2>/dev/null | grep -E "^(Version|Architecture|Size)"
    rc=0
    PROV=$(rpm -qp --provides "$PKG" 2>/dev/null | sed 's/ *$//')    # e.g. config(strata-player) is self-provided
    while read -r req; do
      case "$req" in rpmlib*|/bin/sh|/usr/bin/sh) continue ;; esac
      grep -qxF "$req" <<<"$PROV" && continue
      rpm -q --whatprovides "$req" >/dev/null 2>&1 && continue
      dnf -q repoquery --whatprovides "$req" 2>/dev/null | grep -q . || { echo "UNRESOLVED: $req"; rc=1; }
    done < <(rpm -qpR "$PKG" 2>/dev/null | sed 's/ *$//' | sort -u)
    [ $rc = 0 ] || exit 1
    echo "requirements OK"
    (cd "$P" && rpm2cpio "$PKG" | cpio -idm --quiet)
  fi
fi
BIN="$P/opt/strata-player/bin"
LIB="$P/opt/strata-player/lib"

echo "=== installed files ==="
ls -l "$P/usr/bin/strata-player" "$P/usr/bin/strata-cli" "$P/usr/share/applications/strata-player.desktop"
for n in 16 32 48 64 128 256 512; do test -s "$P/usr/share/icons/hicolor/${n}x${n}/apps/strata-player.png"; done
echo "icons 16..512 OK"
(ls "$BIN" "$LIB" 2>/dev/null | head -40) || true

echo "=== ldd: nothing may be not found ==="
rc=0
for b in "$BIN"/* $(find "$LIB" -name "*.so*" -type f 2>/dev/null); do
  if ldd "$b" 2>&1 | grep -q "not found"; then echo "MISSING in $b:"; ldd "$b" | grep "not found"; rc=1; fi
done
[ $rc = 0 ] || exit 1
echo "ldd OK"
echo "-- FFmpeg libs resolved for strata-cli:"; ldd "$BIN/strata-cli" | grep -E "libav(format|codec)"

echo "=== strata-cli --version ==="
"$BIN/strata-cli" --version
echo "=== strata-cli --probe ==="
PROBE=$("$BIN/strata-cli" --probe "$OUT/lp-smoke.ts")
echo "$PROBE" | head -30
echo "$PROBE" | grep -qi -E "mpeg2|h264|video" || { echo "probe found no video"; exit 1; }
echo "probe OK"

echo "=== strata-player --screenshot (Xvfb + Mesa software GL; QOpenGLWidget does not work on the offscreen platform) ==="
if [ -n "${LP_SKIP_GUI_TEST:-}" ]; then echo "SKIPPED (LP_SKIP_GUI_TEST)"; else
  if [ $MODE = install ]; then   # test-only packages, not dependencies of strata-player
    if [ $FMT = deb ]; then apt-get install -y -qq xvfb xauth libgl1-mesa-dri libegl1 >/dev/null
    else dnf -y -q install xorg-x11-server-Xvfb xorg-x11-xauth mesa-dri-drivers mesa-libEGL >/dev/null; fi
  fi
  S=$(mktemp -d)/s.png
  env -u QT_QPA_PLATFORM xvfb-run -a -s "-screen 0 1280x800x24" "$BIN/strata-player" --screenshot "$S" --quit-after 3 "$OUT/lp-smoke.ts" 2>&1 | tail -5
  test -s "$S" || { echo "no screenshot produced"; exit 1; }
  [ "$(head -c4 "$S" | tail -c3)" = PNG ] || { echo "not a PNG"; exit 1; }
  ls -l "$S"; echo "screenshot OK"
fi
echo "=== ALL OK ($FMT, $MODE) ==="
