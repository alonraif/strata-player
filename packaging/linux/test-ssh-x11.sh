#!/usr/bin/env bash
# End-to-end test of "run the player over ssh -X on a machine with no desktop" (runs in CI, needs Docker).
# Usage: test-ssh-x11.sh ubuntu24|ubuntu26|rocky9      (PLATFORM=linux/amd64 to force arch)
#
#   server: the PLAIN distro image + openssh-server + the package from ./out/ (apt/dnf install). xauth and the Qt
#           xcb libraries must arrive through the package's own dependencies - nothing else installs them.
#           User with an authorized key, X11Forwarding yes, sshd in the foreground.
#   client: ubuntu:24.04 with Xvfb :99 (stands in for the user's X server / XQuartz), openssh-client, ffmpeg.
#
# Checks: 1) `ssh -X server strata-player --quit-after 10 sample.ts` draws a window on Xvfb (screenshot is not uniform
#            and the centre region has many colours = video rendered); the screenshot is kept as out/ssh-x11-<distro>.png
#         2) `ssh server strata-player` (no -X) exits 1 with the "No display" message.
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/_common.sh"
DISTRO=${1:?ubuntu24|ubuntu26|rocky9}
ensure_docker
PLAT=${PLATFORM:+--platform $PLATFORM}
case "$DISTRO" in
  ubuntu24) BASE=ubuntu:24.04; FMT=deb; TAG=ubuntu24.04 ;;
  ubuntu26) BASE=ubuntu:26.04; FMT=deb; TAG=ubuntu26.04 ;;
  rocky9)   BASE=rockylinux:9; FMT=rpm ;;
  *) echo "usage: $0 ubuntu24|ubuntu26|rocky9" >&2; exit 2 ;;
esac
if [ $FMT = deb ]; then PKGNAME=$(cd "$OUT" && ls strata-player_*_"$TAG"_*.deb | head -1)
else PKGNAME=$(cd "$OUT" && ls strata-player-*.rpm | head -1); fi
[ -n "$PKGNAME" ] || { echo "no package for $DISTRO in $OUT (run build-$FMT.sh first)" >&2; exit 1; }
SHOT="$OUT/ssh-x11-$DISTRO.png"
rm -f "$SHOT"

NET=lp-ssh-$$ SRV=lp-ssh-server-$$ CLI=lp-ssh-client-$$
cleanup() {
  docker logs "$SRV" 2>&1 | tail -20 || true
  docker rm -f "$SRV" "$CLI" >/dev/null 2>&1 || true
  docker network rm "$NET" >/dev/null 2>&1 || true
}
trap cleanup EXIT
fail() { echo "FAIL: $*" >&2; exit 1; }
wait_for() {   # wait_for <container> <file> <seconds>
  for _ in $(seq 1 "$3"); do docker exec "$1" test -f "$2" 2>/dev/null && return 0; sleep 1; done
  return 1
}
docker network create "$NET" >/dev/null

echo "=== client: Xvfb :99 + ssh client + sample media ==="
docker run -d --name "$CLI" --network "$NET" $PLAT ubuntu:24.04 sleep infinity >/dev/null
docker exec "$CLI" bash -c '
  set -e
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq
  apt-get install -y -qq xvfb openssh-client x11-apps x11-utils imagemagick ffmpeg >/dev/null
  ssh-keygen -q -t ed25519 -N "" -f /root/.ssh/id_ed25519
  ffmpeg -loglevel error -f lavfi -i testsrc=size=1280x720:rate=30 -f lavfi -i sine=frequency=440 -t 30 \
         -c:v libx264 -pix_fmt yuv420p -c:a aac -f mpegts /tmp/sample.ts
  (Xvfb :99 -screen 0 1280x800x24 >/tmp/xvfb.log 2>&1 &)
  for i in $(seq 1 20); do xdpyinfo -display :99 >/dev/null 2>&1 && break; sleep 0.5; done
  xdpyinfo -display :99 >/dev/null
'
PUBKEY=$(docker exec "$CLI" cat /root/.ssh/id_ed25519.pub)
docker cp "$CLI:/tmp/sample.ts" "$OUT/ssh-x11-sample.ts"

echo "=== server: $BASE + openssh-server + $PKGNAME ==="
docker run -d --name "$SRV" --network "$NET" --hostname server $PLAT -e PUBKEY="$PUBKEY" \
  -v "$OUT":/out:ro "$BASE" bash -c '
  set -e
  if [ "'$FMT'" = deb ]; then
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    apt-get install -y -qq openssh-server >/dev/null
    apt-get install -y -qq /out/'"$PKGNAME"' >/dev/null     # xauth + libxcb-cursor0 must come in as dependencies
    apt-get install -y -qq fonts-dejavu-core >/dev/null      # test only: text in the screenshot
    mkdir -p /run/sshd
  else
    dnf -y -q install epel-release >/dev/null
    dnf -y -q config-manager --set-enabled crb 2>/dev/null || dnf -y -q install dnf-plugins-core >/dev/null
    dnf -y -q install openssh-server >/dev/null
    dnf -y -q install /out/'"$PKGNAME"' >/dev/null           # xorg-x11-xauth + xcb-util-cursor must come in as requirements
    dnf -y -q install dejavu-sans-fonts >/dev/null           # test only
    ssh-keygen -A
  fi
  command -v xauth >/dev/null || { echo "xauth was not installed by the package dependencies"; exit 1; }
  useradd -m -s /bin/bash tester
  install -d -m 700 -o tester -g tester /home/tester/.ssh
  echo "$PUBKEY" > /home/tester/.ssh/authorized_keys
  chown tester:tester /home/tester/.ssh/authorized_keys; chmod 600 /home/tester/.ssh/authorized_keys
  mkdir -p /media
  sed -i "/^#\?X11Forwarding/d" /etc/ssh/sshd_config
  sed -i "1i X11Forwarding yes" /etc/ssh/sshd_config    # first match wins, ahead of any Include
  touch /tmp/ready
  exec /usr/sbin/sshd -D -e
' >/dev/null
wait_for "$SRV" /tmp/ready 300 || { docker logs "$SRV" 2>&1 | tail -40; fail "server did not become ready"; }
docker cp "$OUT/ssh-x11-sample.ts" "$SRV:/media/sample.ts"
docker exec "$SRV" chmod 644 /media/sample.ts
rm -f "$OUT/ssh-x11-sample.ts"

SSH='ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR'
for _ in $(seq 1 30); do docker exec "$CLI" $SSH tester@server true 2>/dev/null && break; sleep 1; done
docker exec "$CLI" $SSH tester@server true || fail "cannot ssh into the server"

echo "=== 1) ssh -X: the window must appear on the client's X server ==="
docker exec -d "$CLI" bash -c "DISPLAY=:99 $SSH -X tester@server 'echo DISPLAY=\$DISPLAY; strata-player --quit-after 10 /media/sample.ts' > /tmp/ssh-x.log 2>&1; echo \$? > /tmp/ssh-x.rc"
sleep 7
docker exec "$CLI" bash -c 'xwd -root -display :99 | (convert xwd:- png:/tmp/shot.png 2>/dev/null || magick xwd:- png:/tmp/shot.png)'
docker cp "$CLI:/tmp/shot.png" "$SHOT"
wait_for "$CLI" /tmp/ssh-x.rc 30 || fail "strata-player did not exit after --quit-after"
echo "--- ssh -X output:"; docker exec "$CLI" cat /tmp/ssh-x.log
RC=$(docker exec "$CLI" cat /tmp/ssh-x.rc)
docker exec "$CLI" grep -q '^DISPLAY=localhost:' /tmp/ssh-x.log || fail "no forwarded DISPLAY on the server (X11 forwarding not active)"
[ "$RC" = 0 ] || fail "strata-player over ssh -X exited with $RC"
docker exec "$CLI" bash -c 'IM=convert; command -v convert >/dev/null || IM="magick"
  C=$($IM /tmp/shot.png -format "%k" info:)
  SD=$($IM /tmp/shot.png -format "%[fx:standard_deviation]" info:)
  CC=$($IM /tmp/shot.png -gravity center -crop 40%x40%+0+0 +repage -format "%k" info:)
  echo "unique colours: full=$C centre=$CC, stddev=$SD"
  awk -v sd="$SD" "BEGIN{exit !(sd>0.01)}" || { echo "screenshot is uniform: no window was drawn"; exit 1; }
  [ "$CC" -gt 50 ] || { echo "centre of the screen has too few colours: video not rendered"; exit 1; }
' || fail "screenshot check (see $SHOT)"
echo "window rendered OK -> $SHOT"

echo "=== 2) no forwarding: clear message, exit 1 ==="
set +e
OUTTXT=$(docker exec "$CLI" env -u DISPLAY $SSH tester@server strata-player 2>&1)
RC=$?
set -e
echo "$OUTTXT"
[ "$RC" = 1 ] || fail "expected exit code 1 without a display, got $RC"
grep -q "No display" <<<"$OUTTXT" || fail "missing the 'No display' message"
echo "=== SSH X11 TEST OK ($DISTRO) ==="
