#!/usr/bin/env bash
# Installs the package from <out-dir> into THIS (fresh) Ubuntu 24.04 / Rocky 9 system and smoke tests it.
# Usage: inside-test-install.sh deb|rpm [out-dir]   (default out-dir: /out)
# Run by test-install.sh inside a clean container, and directly by the GitLab install:* jobs.
set -euo pipefail
FMT=${1:?deb|rpm}
OUT=${2:-/out}
export QT_QPA_PLATFORM=offscreen
echo "=== fresh $(. /etc/os-release; echo $PRETTY_NAME) $(uname -m) ==="
if [ $FMT = deb ]; then
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq
  apt-get install -y -qq $OUT/strata-player_*_$(dpkg --print-architecture).deb >/dev/null
  dpkg -s strata-player | grep -E "^(Version|Depends)"
else
  dnf -y -q install epel-release >/dev/null
  dnf -y -q config-manager --set-enabled crb 2>/dev/null || dnf -y -q install dnf-plugins-core >/dev/null
  dnf -y -q install $OUT/strata-player-*.$(uname -m).rpm >/dev/null
  rpm -qi strata-player | grep -E "^(Version|Architecture|Size)"
  echo "-- Requires:"; rpm -qR strata-player | grep -vE "^rpmlib|^/bin/sh|^(libc|libm|libdl|libpthread|ld-linux|libgcc_s|libstdc\+\+)" | head -30
fi

echo "=== installed files ==="
ls -l /usr/bin/strata-player /usr/bin/strata-cli /usr/share/applications/strata-player.desktop /usr/share/icons/hicolor/512x512/apps/strata-player.png
(ls /opt/strata-player /opt/strata-player/bin /opt/strata-player/lib 2>/dev/null | head -40) || true

echo "=== ldd: nothing may be not found ==="
rc=0
for b in /opt/strata-player/bin/* $(find /opt/strata-player/lib -name "*.so*" -type f 2>/dev/null); do
  if ldd "$b" 2>&1 | grep -q "not found"; then echo "MISSING in $b:"; ldd "$b" | grep "not found"; rc=1; fi
done
[ $rc = 0 ] && echo "ldd OK"
[ $rc = 0 ]

echo "-- FFmpeg libs resolved for strata-cli:"; ldd /opt/strata-player/bin/strata-cli | grep -E "libav(format|codec)"

echo "=== strata-cli --version ==="
strata-cli --version
echo "=== strata-cli --probe ==="
PROBE=$(strata-cli --probe $OUT/lp-smoke.ts)
echo "$PROBE" | head -30
echo "$PROBE" | grep -qi -E "mpeg2|h264|video" && echo "probe OK"

echo "=== strata-player --screenshot (Xvfb + Mesa software GL; QOpenGLWidget does not work on the offscreen platform) ==="
if [ -n "${LP_SKIP_GUI_TEST:-}" ]; then echo "SKIPPED (LP_SKIP_GUI_TEST)"; else
  # test-only packages: a virtual X server and software GL (not dependencies of strata-player)
  if [ $FMT = deb ]; then apt-get install -y -qq xvfb libgl1-mesa-dri libegl1 >/dev/null
  else dnf -y -q install xorg-x11-server-Xvfb xorg-x11-xauth mesa-dri-drivers mesa-libEGL >/dev/null; fi
  if grep -qa screenshot /opt/strata-player/bin/strata-player; then
    rm -f /tmp/s.png
    env -u QT_QPA_PLATFORM xvfb-run -a -s "-screen 0 1280x800x24" strata-player --screenshot /tmp/s.png --quit-after 3 $OUT/lp-smoke.ts 2>&1 | tail -5
    test -s /tmp/s.png || { echo "no screenshot produced"; exit 1; }
    [ "$(head -c4 /tmp/s.png | tail -c3)" = PNG ] || { echo "not a PNG"; exit 1; }
    ls -l /tmp/s.png; echo "screenshot OK"
  else
    echo "--screenshot not implemented in this build; checking the GUI stays up for 4s (Xvfb)"
    rc=0; timeout 4 env -u QT_QPA_PLATFORM xvfb-run -a strata-player $OUT/lp-smoke.ts >/tmp/gui.log 2>&1 || rc=$?
    head -5 /tmp/gui.log
    [ $rc = 124 ] || { echo "GUI exited early rc=$rc"; exit 1; }
    echo "GUI alive OK"
  fi
fi
echo "=== ALL OK ($FMT) ==="
