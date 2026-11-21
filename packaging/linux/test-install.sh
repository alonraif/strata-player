#!/usr/bin/env bash
# Install the package from ./out/ into a FRESH base container and smoke test it.
# Usage: test-install.sh deb|rpm      (PLATFORM=linux/amd64 to force arch)
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/_common.sh"
FMT=${1:?deb|rpm}
ensure_docker
PLAT=${PLATFORM:+--platform $PLATFORM}
case "$FMT" in
  deb) BASE=ubuntu:24.04 ;;
  rpm) BASE=rockylinux:9 ;;
  *) echo "usage: $0 deb|rpm" >&2; exit 2 ;;
esac
ls "$OUT"/*."$FMT" >/dev/null || { echo "no .$FMT in $OUT (run build-$FMT.sh first)" >&2; exit 1; }
[ -f "$OUT/lp-smoke.ts" ] || { echo "missing $OUT/lp-smoke.ts" >&2; exit 1; }

docker run --rm $PLAT -v "$OUT":/out:ro "$BASE" bash -euo pipefail -c '
FMT='"$FMT"'
export QT_QPA_PLATFORM=offscreen
echo "=== fresh $(. /etc/os-release; echo $PRETTY_NAME) $(uname -m) ==="
if [ $FMT = deb ]; then
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq
  apt-get install -y -qq /out/liveu-player_*_$(dpkg --print-architecture).deb >/dev/null
  dpkg -s liveu-player | grep -E "^(Version|Depends)"
else
  dnf -y -q install epel-release >/dev/null
  dnf -y -q config-manager --set-enabled crb 2>/dev/null || dnf -y -q install dnf-plugins-core >/dev/null
  dnf -y -q install /out/liveu-player-*.$(uname -m).rpm >/dev/null
  rpm -qi liveu-player | grep -E "^(Version|Architecture|Size)"
  echo "-- Requires:"; rpm -qR liveu-player | grep -vE "^rpmlib|^/bin/sh|^(libc|libm|libdl|libpthread|ld-linux|libgcc_s|libstdc\+\+)" | head -30
fi

echo "=== installed files ==="
ls -l /usr/bin/liveu-player /usr/bin/liveu-cli /usr/share/applications/liveu-player.desktop /usr/share/icons/hicolor/512x512/apps/liveu-player.png
(ls /opt/liveu-player /opt/liveu-player/bin /opt/liveu-player/lib 2>/dev/null | head -40) || true

echo "=== ldd: nothing may be not found ==="
rc=0
for b in /opt/liveu-player/bin/* $(find /opt/liveu-player/lib -name "*.so*" -type f 2>/dev/null); do
  if ldd "$b" 2>&1 | grep -q "not found"; then echo "MISSING in $b:"; ldd "$b" | grep "not found"; rc=1; fi
done
[ $rc = 0 ] && echo "ldd OK"
[ $rc = 0 ]

echo "-- FFmpeg libs resolved for liveu-cli:"; ldd /opt/liveu-player/bin/liveu-cli | grep -E "libav(format|codec)"

echo "=== liveu-cli --version ==="
liveu-cli --version
echo "=== liveu-cli --probe ==="
PROBE=$(liveu-cli --probe /out/lp-smoke.ts)
echo "$PROBE" | head -30
echo "$PROBE" | grep -qi -E "mpeg2|h264|video" && echo "probe OK"

echo "=== liveu-player --screenshot (Xvfb + Mesa software GL; QOpenGLWidget does not work on the offscreen platform) ==="
if [ -n "${LP_SKIP_GUI_TEST:-}" ]; then echo "SKIPPED (LP_SKIP_GUI_TEST)"; else
  # test-only packages: a virtual X server and software GL (not dependencies of liveu-player)
  if [ $FMT = deb ]; then apt-get install -y -qq xvfb libgl1-mesa-dri libegl1 >/dev/null
  else dnf -y -q install xorg-x11-server-Xvfb xorg-x11-xauth mesa-dri-drivers mesa-libEGL >/dev/null; fi
  if grep -qa screenshot /opt/liveu-player/bin/liveu-player; then
    rm -f /tmp/s.png
    env -u QT_QPA_PLATFORM xvfb-run -a -s "-screen 0 1280x800x24" liveu-player --screenshot /tmp/s.png --quit-after 3 /out/lp-smoke.ts 2>&1 | tail -5
    test -s /tmp/s.png || { echo "no screenshot produced"; exit 1; }
    [ "$(head -c4 /tmp/s.png | tail -c3)" = PNG ] || { echo "not a PNG"; exit 1; }
    ls -l /tmp/s.png; echo "screenshot OK"
  else
    echo "--screenshot not implemented in this build; checking the GUI stays up for 4s (Xvfb)"
    rc=0; timeout 4 env -u QT_QPA_PLATFORM xvfb-run -a liveu-player /out/lp-smoke.ts >/tmp/gui.log 2>&1 || rc=$?
    head -5 /tmp/gui.log
    [ $rc = 124 ] || { echo "GUI exited early rc=$rc"; exit 1; }
    echo "GUI alive OK"
  fi
fi
echo "=== ALL OK ($FMT) ==="
'
