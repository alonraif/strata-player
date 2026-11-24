#!/usr/bin/env bash
# Strata Player integration tests (macOS + Linux).
#
# Uses an existing build (does not build anything):
#   BUILD_DIR=build-core tests/integration/run_all.sh
# Env:
#   BUILD_DIR   build directory (default: build-core)
#   FFMPEG      ffmpeg binary (default: ffmpeg in PATH, else /opt/homebrew/opt/ffmpeg-full/bin/ffmpeg)
#   REGEN=1     regenerate media in tests/media/generated even if present
#   SKIP_LIVE=1 skip the network (UDP/SRT/RTP/HLS/RTMP) tests
#   SKIP_NDI=1  skip the NDI tests (also skipped when strata-cli reports NDI unavailable or
#               tests/ndi_send was not built, i.e. the build has no NDI SDK)
set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-build-core}"
case "$BUILD_DIR" in /*) ;; *) BUILD_DIR="$ROOT/$BUILD_DIR" ;; esac
CLI="$BUILD_DIR/src/core/strata-cli"
GEN_CC="$BUILD_DIR/tests/gen_cc"
MEDIA="$ROOT/tests/media/generated"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/lp_integration.XXXXXX")"
PY=python3

if [ -z "${FFMPEG:-}" ]; then
  if command -v ffmpeg >/dev/null 2>&1; then FFMPEG="$(command -v ffmpeg)";
  elif [ -x /opt/homebrew/opt/ffmpeg-full/bin/ffmpeg ]; then FFMPEG=/opt/homebrew/opt/ffmpeg-full/bin/ffmpeg;
  else echo "ffmpeg not found"; exit 2; fi
fi
FF=("$FFMPEG" -hide_banner -loglevel error -nostdin -y)

[ -x "$CLI" ] || { echo "strata-cli not found at $CLI (build target strata-cli first)"; exit 2; }
mkdir -p "$MEDIA"

PIDS=()
cleanup() {
  for p in "${PIDS[@]:-}"; do [ -n "$p" ] && kill "$p" 2>/dev/null; done
  wait 2>/dev/null
  rm -rf "$WORK"
}
trap cleanup EXIT

NAMES=(); RESULTS=(); NOTES=()
record() { NAMES+=("$1"); RESULTS+=("$2"); NOTES+=("${3:-}"); printf '%-34s %s %s\n' "$1" "$2" "${3:-}"; }

# pycheck <json-file> <python-expr over d> : exit 0 if expression is truthy
pycheck() {
  "$PY" - "$1" "$2" <<'EOF'
import json, sys
path, expr = sys.argv[1], sys.argv[2]
with open(path) as f:
    txt = f.read().strip()
lines = [l for l in txt.splitlines() if l.strip()]
try:
    d = json.loads(txt)
except Exception:
    d = json.loads(lines[-1]) if lines else {}
events = []
for l in lines:
    try:
        o = json.loads(l)
        if isinstance(o, dict) and "type" in o and "summary" not in o:
            events.append(o)
    except Exception:
        pass
s = d.get("summary", {}) if isinstance(d, dict) else {}
ok = eval(expr, {"d": d, "s": s, "events": events, "any": any, "len": len, "abs": abs})
if not ok:
    sys.stderr.write("check failed: %s\n" % expr)
sys.exit(0 if ok else 1)
EOF
}

free_port() { "$PY" -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()'; }

gen() { # gen <file> <ffmpeg args...>
  local out="$MEDIA/$1"; shift
  if [ -s "$out" ] && [ -z "${REGEN:-}" ]; then return 0; fi
  "${FF[@]}" "$@" "$out" 2>"$WORK/gen.err" || { cat "$WORK/gen.err"; rm -f "$out"; return 1; }
}

has_encoder() { "$FFMPEG" -hide_banner -encoders 2>/dev/null | grep -q " $1 "; }

echo "== generating media in $MEDIA"
LAVFI_SINE=(-f lavfi -i "sine=frequency=1000:sample_rate=48000")
gen h264_aac_1080i.ts -f lavfi -i "testsrc2=size=1920x1080:rate=30000/1001" "${LAVFI_SINE[@]}" -t 8 \
  -vf setfield=tff -c:v libx264 -preset veryfast -flags +ildct+ilme -x264-params "tff=1:keyint=30:min-keyint=30:colorprim=bt709:transfer=bt709:colormatrix=bt709" \
  -b:v 5M -maxrate 5M -bufsize 5M -pix_fmt yuv420p -colorspace bt709 -color_primaries bt709 -color_trc bt709 \
  -c:a aac -ac 2 -b:a 128k -muxrate 7M -f mpegts && record "gen h264_aac_1080i.ts" PASS || record "gen h264_aac_1080i.ts" FAIL
gen mpeg2_tc.ts -f lavfi -i "testsrc2=size=1920x1080:rate=30000/1001" "${LAVFI_SINE[@]}" -t 5 \
  -vf setfield=tff -c:v mpeg2video -b:v 15M -flags +ildct+ilme -g 15 -pix_fmt yuv420p -timecode "10:00:00;00" \
  -c:a mp2 -b:a 192k -f mpegts && record "gen mpeg2_tc.ts (GOP TC)" PASS || record "gen mpeg2_tc.ts (GOP TC)" FAIL
gen hevc_hlg.ts -f lavfi -i "testsrc2=size=1280x720:rate=50" "${LAVFI_SINE[@]}" -t 4 \
  -c:v libx265 -preset ultrafast -pix_fmt yuv420p10le -color_primaries bt2020 -color_trc arib-std-b67 -colorspace bt2020nc \
  -x265-params "log-level=error:colorprim=bt2020:transfer=arib-std-b67:colormatrix=bt2020nc:keyint=50" \
  -c:a aac -b:a 128k -f mpegts && record "gen hevc_hlg.ts" PASS || record "gen hevc_hlg.ts" FAIL
gen hevc_hdr10.ts -f lavfi -i "testsrc2=size=1280x720:rate=25" -t 3 \
  -c:v libx265 -preset ultrafast -pix_fmt yuv420p10le -color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc \
  -x265-params "log-level=error:hdr10=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1000,400:keyint=25" \
  -f mpegts && record "gen hevc_hdr10.ts" PASS || record "gen hevc_hdr10.ts" FAIL
gen h264_aac.mp4 -f lavfi -i "testsrc2=size=1280x720:rate=30000/1001" -f lavfi -i "sine=frequency=440:sample_rate=48000" -t 5 \
  -c:v libx264 -preset veryfast -pix_fmt yuv420p -colorspace bt709 -color_primaries bt709 -color_trc bt709 -g 30 \
  -c:a aac -ac 2 -movflags +faststart && record "gen h264_aac.mp4" PASS || record "gen h264_aac.mp4" FAIL
gen prores_tc.mov -f lavfi -i "testsrc2=size=1920x1080:rate=25" "${LAVFI_SINE[@]}" -t 2 \
  -c:v prores_ks -profile:v 3 -pix_fmt yuv422p10le -timecode 01:00:00:00 -c:a pcm_s24le -ac 2 \
  && record "gen prores_tc.mov" PASS || record "gen prores_tc.mov" FAIL
MXF_OK=1
if "$FFMPEG" -hide_banner -muxers 2>/dev/null | grep -q " mxf "; then
  gen xdcam_tc.mxf -f lavfi -i "testsrc2=size=1920x1080:rate=25" "${LAVFI_SINE[@]}" -t 2 \
    -c:v mpeg2video -pix_fmt yuv422p -b:v 50M -minrate 50M -maxrate 50M -bufsize 17825792 -g 12 -bf 2 \
    -flags +ildct+ilme -qmax 28 -intra_vlc 1 -non_linear_quant 1 -dc 10 -timecode 02:00:00:00 \
    -c:a pcm_s24le -ar 48000 -ac 1 -f mxf && record "gen xdcam_tc.mxf" PASS || { MXF_OK=0; record "gen xdcam_tc.mxf" FAIL; }
else
  MXF_OK=0; record "gen xdcam_tc.mxf" SKIP "ffmpeg has no mxf muxer"
fi
AV1_ENC=""
has_encoder libsvtav1 && AV1_ENC="libsvtav1 -preset 12"
[ -z "$AV1_ENC" ] && has_encoder libaom-av1 && AV1_ENC="libaom-av1 -cpu-used 8 -row-mt 1"
if [ -n "$AV1_ENC" ]; then
  # shellcheck disable=SC2086
  gen av1.mkv -f lavfi -i "testsrc2=size=640x360:rate=30" -f lavfi -i "sine=frequency=500:sample_rate=48000" -t 3 \
    -c:v $AV1_ENC -pix_fmt yuv420p -g 30 -c:a libopus -b:a 96k && record "gen av1.mkv" PASS || record "gen av1.mkv" FAIL
else
  record "gen av1.mkv" SKIP "no AV1 encoder"
fi
if [ -x "$GEN_CC" ]; then
  if [ ! -s "$MEDIA/cc.ts" ] || [ -n "${REGEN:-}" ]; then "$GEN_CC" "$MEDIA/cc.ts" 12 >/dev/null 2>"$WORK/gencc.err"; fi
  [ -s "$MEDIA/cc.ts" ] && record "gen cc.ts (gen_cc)" PASS || record "gen cc.ts (gen_cc)" FAIL "$(tail -1 "$WORK/gencc.err" 2>/dev/null)"
else
  record "gen cc.ts (gen_cc)" FAIL "gen_cc not built"
fi

echo "== file tests"
probe_check() { # probe_check <name> <file> <expr>
  local name="$1" file="$2" expr="$3"
  [ -s "$file" ] || { record "$name" SKIP "missing media"; return; }
  if "$CLI" --probe "$file" --json >"$WORK/probe.json" 2>"$WORK/probe.err" && pycheck "$WORK/probe.json" "$expr" 2>>"$WORK/probe.err"; then
    record "$name" PASS
  else
    record "$name" FAIL "$(tail -1 "$WORK/probe.err")"
  fi
}
dump_check() { # dump_check <name> <url> <expr> [extra cli args...]
  local name="$1" url="$2" expr="$3"; shift 3
  if [ "${url#/}" != "$url" ] && [ ! -s "$url" ]; then record "$name" SKIP "missing media"; return; fi
  if "$CLI" --dump-events "$url" "$@" >"$WORK/dump.json" 2>"$WORK/dump.err" && pycheck "$WORK/dump.json" "$expr" 2>>"$WORK/dump.err"; then
    record "$name" PASS
  else
    record "$name" FAIL "$(tail -1 "$WORK/dump.err")"
  fi
}
V='d["streams"][0]'
probe_check "probe h264 1080i TS" "$MEDIA/h264_aac_1080i.ts" \
  "$V['codec_name']=='h264' and $V['width']==1920 and $V['height']==1080 and $V['field_order']=='tff' and abs($V['avg_frame_rate']-29.97)<0.01 and $V['color_primaries']=='bt709' and d['streams'][1]['channel_layout']=='stereo' and d['streams'][1]['sample_rate']==48000 and d['container']['programs'][0]['pmt_pid']==4096"
dump_check "play h264 1080i TS (--fast)" "$MEDIA/h264_aac_1080i.ts" "s['video_frames']>=200 and s['audio_frames']>100 and s['ts']['total_packets']>0" --fast
probe_check "probe mpeg2 TS" "$MEDIA/mpeg2_tc.ts" "$V['codec_name']=='mpeg2video' and $V['profile']=='Main' and $V['level']=='High'"
dump_check "mpeg2 GOP timecode event" "$MEDIA/mpeg2_tc.ts" "any(e['type']=='timecode' and e['data']['timecode'].startswith('10:00:00') for e in events) and not any('discontinuity' in e['title'] for e in events)" --fast
probe_check "probe HEVC 10-bit HLG" "$MEDIA/hevc_hlg.ts" "$V['codec_name']=='hevc' and $V['bit_depth']==10 and $V['hdr_format']=='HLG' and $V['color_transfer']=='arib-std-b67' and $V['profile']=='Main 10'"
dump_check "play HEVC HLG (--fast)" "$MEDIA/hevc_hlg.ts" "s['video_frames']>=190" --fast
probe_check "probe HEVC HDR10" "$MEDIA/hevc_hdr10.ts" "$V['hdr_format']=='HDR10' and $V['color_transfer']=='smpte2084'"
dump_check "HDR10 metadata event" "$MEDIA/hevc_hdr10.ts" "any(e['type']=='hdr' and abs(e['data']['content_light_level']['max_cll']-1000)<1 for e in events)" --fast
probe_check "probe MP4" "$MEDIA/h264_aac.mp4" "d['container']['format_name'].startswith('mov') and $V['profile']=='High' and abs($V['avg_frame_rate']-29.97)<0.01"
dump_check "play MP4 realtime (5 s)" "$MEDIA/h264_aac.mp4" "s['video_frames']>=140 and s['stats']['video_frames_dropped']<=5"
probe_check "probe ProRes MOV + timecode" "$MEDIA/prores_tc.mov" "$V['codec_name']=='prores' and $V['chroma']=='4:2:2' and $V['bit_depth']==10 and $V['timecode']=='01:00:00:00'"
dump_check "ProRes MOV timecode event" "$MEDIA/prores_tc.mov" "any(e['type']=='timecode' and e['data']['timecode']=='01:00:00:00' for e in events) and s['video_frames']==50" --fast
if [ "$MXF_OK" = 1 ]; then
  probe_check "probe XDCAM MXF + timecode" "$MEDIA/xdcam_tc.mxf" "d['container']['format_name']=='mxf' and $V['codec_name']=='mpeg2video' and $V['chroma']=='4:2:2' and $V['timecode'].startswith('02:00:00')"
  dump_check "play MXF (--fast)" "$MEDIA/xdcam_tc.mxf" "s['video_frames']>=50 and any(e['type']=='timecode' for e in events)" --fast
else
  record "probe XDCAM MXF + timecode" SKIP; record "play MXF (--fast)" SKIP
fi
probe_check "probe AV1 MKV" "$MEDIA/av1.mkv" "$V['codec_name']=='av1' and d['streams'][1]['codec_name']=='opus'"
dump_check "play AV1 MKV (--fast)" "$MEDIA/av1.mkv" "s['video_frames']>=85" --fast
dump_check "CEA-608 captions (gen_cc)" "$MEDIA/cc.ts" "any(e['type']=='caption' and 'LIVEU TEST CAPTION' in e['data']['text'] for e in events)" --fast

SCTE_PY="$ROOT/tests/tools/make_scte35_ts.py"
if [ -f "$SCTE_PY" ]; then
  if "$PY" "$SCTE_PY" "$MEDIA/h264_aac_1080i.ts" "$WORK/scte.ts" --interval 2 >"$WORK/scte_gen.json" 2>"$WORK/scte_gen.err"; then
    cp "$WORK/scte.ts" "$MEDIA/scte35.ts"
    dump_check "SCTE-35 events" "$MEDIA/scte35.ts" "len([e for e in events if e['type']=='scte35'])>=2 and s['ts']['scte35_sections']>=2" --fast
  else
    record "SCTE-35 events" FAIL "make_scte35_ts.py: $(tail -1 "$WORK/scte_gen.err")"
  fi
else
  record "SCTE-35 events" SKIP "tests/tools/make_scte35_ts.py missing"
fi

if "$CLI" --dump-events "$WORK/nope.mp4" >/dev/null 2>"$WORK/nope.err"; then record "open error -> exit!=0" FAIL "exit code 0";
elif [ -s "$WORK/nope.err" ]; then record "open error -> exit!=0" PASS; else record "open error -> exit!=0" FAIL "no stderr message"; fi
# without the SDK: "NDI support not built"; with it: "NDI source not found" after the timeout
if "$CLI" --dump-events "ndi://NOSUCH" --timeout 2 2>"$WORK/ndi.err" >/dev/null; then record "NDI missing source -> error" FAIL;
elif grep -q "NDI" "$WORK/ndi.err"; then record "NDI missing source -> error" PASS; else record "NDI missing source -> error" FAIL "$(cat "$WORK/ndi.err")"; fi

if [ -z "${SKIP_LIVE:-}" ]; then
  echo "== live tests"
  # paced UDP sender: raw TS bytes in 1316-byte datagrams at the file's bitrate
  cat >"$WORK/udp_send.py" <<'EOF'
import socket, sys, time, os
path, host, port, seconds = sys.argv[1], sys.argv[2], int(sys.argv[3]), float(sys.argv[4])
data = open(path, "rb").read()
rate = float(sys.argv[5]) if len(sys.argv) > 5 else 0
if rate <= 0:
    rate = 7e6
bps = rate / 8.0
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4 << 20)
t0 = time.monotonic(); sent = 0; off = 0
while time.monotonic() - t0 < seconds:
    if off + 1316 > len(data):
        off = 0  # loop the file (CC/PCR discontinuity at the wrap is fine for this test)
        break
    s.sendto(data[off:off + 1316], (host, port))
    off += 1316; sent += 1316
    ahead = sent / bps - (time.monotonic() - t0)
    if ahead > 0.002:
        time.sleep(ahead)
EOF
  cat >"$WORK/substr.py" <<'EOF'
import sys
src = open(sys.argv[1], "rb").read(); rec = open(sys.argv[2], "rb").read()
if len(rec) < 188 * 100:
    print("recording too small: %d bytes" % len(rec)); sys.exit(1)
if rec[0] != 0x47 or rec[188] != 0x47:
    print("recording does not start on a 0x47 boundary"); sys.exit(1)
pos = src.find(rec)
if pos < 0:
    # find the first mismatch for diagnostics
    p = src.find(rec[:4096])
    print("recording is not a contiguous substring of the source (head found at %d, len %d)" % (p, len(rec))); sys.exit(1)
print("ok: %d bytes at source offset %d" % (len(rec), pos))
EOF
  SRC_TS="$MEDIA/h264_aac_1080i.ts"
  SRC_RATE=7000000   # -muxrate of h264_aac_1080i.ts

  # --- UDP record byte-exact
  P=$(free_port); OUT="$WORK/udp_rec"; mkdir -p "$OUT"
  "$CLI" --record "udp://127.0.0.1:$P" --out "$OUT" --duration 5 --file udp.ts >"$WORK/udp_rec.json" 2>"$WORK/udp_rec.err" &
  RECPID=$!; PIDS+=("$RECPID")
  sleep 0.7
  "$PY" "$WORK/udp_send.py" "$SRC_TS" 127.0.0.1 "$P" 6 "$SRC_RATE" &
  SENDPID=$!; PIDS+=("$SENDPID")
  wait "$RECPID"; RC=$?
  wait "$SENDPID" 2>/dev/null
  if [ $RC -eq 0 ] && msg=$("$PY" "$WORK/substr.py" "$SRC_TS" "$OUT/udp.ts"); then record "UDP record byte-exact" PASS "$msg"
  else record "UDP record byte-exact" FAIL "rc=$RC ${msg:-} $(tail -1 "$WORK/udp_rec.err")"; fi

  # --- UDP split + no-preroll
  P=$(free_port); OUT="$WORK/udp_split"; mkdir -p "$OUT"
  "$CLI" --record "udp://127.0.0.1:$P" --out "$OUT" --duration 4 --file split.ts --split-bytes 1000000 --no-preroll >"$WORK/udp_split.json" 2>"$WORK/udp_split.err" &
  RECPID=$!; PIDS+=("$RECPID")
  sleep 0.5
  "$PY" "$WORK/udp_send.py" "$SRC_TS" 127.0.0.1 "$P" 5 "$SRC_RATE" &
  SENDPID=$!; PIDS+=("$SENDPID")
  wait "$RECPID"; RC=$?; wait "$SENDPID" 2>/dev/null
  cat "$OUT"/split_*.ts >"$WORK/split_cat.ts" 2>/dev/null
  if [ $RC -eq 0 ] && pycheck "$WORK/udp_split.json" "d['file_count']>=2 and d['raw_mode']" 2>/dev/null && msg=$("$PY" "$WORK/substr.py" "$SRC_TS" "$WORK/split_cat.ts"); then
    record "UDP record split (concat exact)" PASS "$(ls "$OUT" | wc -l | tr -d ' ') files"
  else record "UDP record split (concat exact)" FAIL "rc=$RC ${msg:-} $(tail -1 "$WORK/udp_split.err")"; fi

  # --- UDP live dump-events (analysis + bounded latency)
  P=$(free_port)
  "$PY" "$WORK/udp_send.py" "$SRC_TS" 127.0.0.1 "$P" 7 "$SRC_RATE" &
  SENDPID=$!; PIDS+=("$SENDPID")
  sleep 0.2
  if "$CLI" --dump-events "udp://127.0.0.1:$P" --duration 5 >"$WORK/udp_dump.json" 2>"$WORK/udp_dump.err" && \
     pycheck "$WORK/udp_dump.json" "s['info']['container']['is_live'] and s['video_frames']>=60 and s['ts']['total_packets']>1000 and s['stats']['video_queue_sec']<2.0" 2>>"$WORK/udp_dump.err"; then
    record "UDP live dump-events" PASS
  else record "UDP live dump-events" FAIL "$(tail -1 "$WORK/udp_dump.err")"; fi
  kill "$SENDPID" 2>/dev/null; wait "$SENDPID" 2>/dev/null

  # --- SRT (ffmpeg listener, strata-cli caller)
  if "$FFMPEG" -hide_banner -protocols 2>/dev/null | grep -q "^ *srt$"; then
    P=$(free_port); OUT="$WORK/srt_rec"; mkdir -p "$OUT"
    "${FF[@]}" -re -i "$SRC_TS" -c copy -f mpegts "srt://127.0.0.1:$P?mode=listener&latency=120000" >/dev/null 2>&1 &
    SENDPID=$!; PIDS+=("$SENDPID")
    sleep 1
    if "$CLI" --record "srt://127.0.0.1:$P?mode=caller&latency=120000" --out "$OUT" --duration 4 --file srt.ts >"$WORK/srt.json" 2>"$WORK/srt.err" && \
       pycheck "$WORK/srt.json" "d['bytes_written']>100000" 2>>"$WORK/srt.err" && \
       "$CLI" --probe "$OUT/srt.ts" --json >"$WORK/srt_probe.json" 2>>"$WORK/srt.err" && \
       pycheck "$WORK/srt_probe.json" "d['streams'][0]['codec_name']=='h264'" 2>>"$WORK/srt.err"; then
      record "SRT record + probe" PASS
    else record "SRT record + probe" FAIL "$(tail -1 "$WORK/srt.err")"; fi
    kill "$SENDPID" 2>/dev/null; wait "$SENDPID" 2>/dev/null
  else
    record "SRT record + probe" SKIP "ffmpeg without libsrt"
  fi

  # --- UDP sender stops for 3 s and restarts: player reports the loss and recovers
  P=$(free_port)
  ( "$PY" "$WORK/udp_send.py" "$SRC_TS" 127.0.0.1 "$P" 4 "$SRC_RATE"; sleep 3; "$PY" "$WORK/udp_send.py" "$SRC_TS" 127.0.0.1 "$P" 5 "$SRC_RATE" ) &
  SENDPID=$!; PIDS+=("$SENDPID")
  sleep 0.2
  if "$CLI" --dump-events "udp://127.0.0.1:$P" --duration 13 >"$WORK/udp_gap.json" 2>"$WORK/udp_gap.err" && \
     pycheck "$WORK/udp_gap.json" "any(e['title']=='input lost, reconnecting' for e in events) and any(e['title']=='reconnected' for e in events) and s['video_frames']>=180" 2>>"$WORK/udp_gap.err"; then
    record "UDP gap -> lost/reconnected" PASS
  else record "UDP gap -> lost/reconnected" FAIL "$(tail -1 "$WORK/udp_gap.err")"; fi
  wait "$SENDPID" 2>/dev/null

  # --- SRT listener goes away for 3 s: caller reconnects, raw recording continues in the same file
  if "$FFMPEG" -hide_banner -protocols 2>/dev/null | grep -q "^ *srt$"; then
    P=$(free_port); OUT="$WORK/srt_gap"; mkdir -p "$OUT"
    ( "${FF[@]}" -re -t 4 -i "$SRC_TS" -c copy -f mpegts "srt://127.0.0.1:$P?mode=listener" >/dev/null 2>&1; sleep 3
      "${FF[@]}" -re -t 6 -i "$SRC_TS" -c copy -f mpegts "srt://127.0.0.1:$P?mode=listener" >/dev/null 2>&1 ) &
    SENDPID=$!; PIDS+=("$SENDPID")
    sleep 1
    "$CLI" --record "srt://127.0.0.1:$P?mode=caller" --out "$OUT" --duration 13 --file gap.ts >"$WORK/srt_gap_rec.json" 2>"$WORK/srt_gap.err" &
    RECPID=$!; PIDS+=("$RECPID")
    wait "$RECPID"; RC=$?; wait "$SENDPID" 2>/dev/null
    # 4 s at 7 Mb/s ~ 3.5 MB: more than ~5 MB in one file means data after the reconnect was appended
    if [ $RC -eq 0 ] && pycheck "$WORK/srt_gap_rec.json" "d['file_count']==1 and d['bytes_written']>5000000" 2>>"$WORK/srt_gap.err"; then
      record "SRT reconnect, recording continues" PASS "$(pycheck "$WORK/srt_gap_rec.json" "print(d['bytes_written']) or True" 2>/dev/null) bytes"
    else record "SRT reconnect, recording continues" FAIL "rc=$RC $(tail -1 "$WORK/srt_gap.err")"; fi
  else
    record "SRT reconnect, recording continues" SKIP "ffmpeg without libsrt"
  fi

  # --- RTP (TS over RTP, header stripped by strata-cli)
  P=$(free_port); OUT="$WORK/rtp_rec"; mkdir -p "$OUT"
  "$CLI" --record "rtp://127.0.0.1:$P" --out "$OUT" --duration 4 --file rtp.ts >"$WORK/rtp.json" 2>"$WORK/rtp.err" &
  RECPID=$!; PIDS+=("$RECPID")
  sleep 0.5
  "${FF[@]}" -re -i "$SRC_TS" -c copy -f rtp_mpegts "rtp://127.0.0.1:$P" >/dev/null 2>&1 &
  SENDPID=$!; PIDS+=("$SENDPID")
  wait "$RECPID"; RC=$?
  kill "$SENDPID" 2>/dev/null; wait "$SENDPID" 2>/dev/null
  if [ $RC -eq 0 ] && "$PY" -c "import sys;d=open('$OUT/rtp.ts','rb').read();sys.exit(0 if len(d)>100000 and d[0]==0x47 and d[188]==0x47 and d[376]==0x47 else 1)" && \
     "$CLI" --probe "$OUT/rtp.ts" --json >"$WORK/rtp_probe.json" 2>>"$WORK/rtp.err" && pycheck "$WORK/rtp_probe.json" "d['streams'][0]['codec_name']=='h264'" 2>>"$WORK/rtp.err"; then
    record "RTP record (header strip)" PASS
  else record "RTP record (header strip)" FAIL "rc=$RC $(tail -1 "$WORK/rtp.err")"; fi

  # --- HLS over local HTTP
  HLSDIR="$WORK/hls"; mkdir -p "$HLSDIR"
  if "${FF[@]}" -i "$MEDIA/h264_aac.mp4" -c copy -f hls -hls_time 1 -hls_playlist_type vod "$HLSDIR/index.m3u8" 2>"$WORK/hls_gen.err"; then
    P=$(free_port)
    "$PY" -m http.server "$P" --bind 127.0.0.1 --directory "$HLSDIR" >/dev/null 2>&1 &
    HTTPPID=$!; PIDS+=("$HTTPPID")
    sleep 1
    URL="http://127.0.0.1:$P/index.m3u8"
    if "$CLI" --probe "$URL" --json >"$WORK/hls_probe.json" 2>"$WORK/hls.err" && pycheck "$WORK/hls_probe.json" "d['container']['format_name']=='hls' and any(x['codec_name']=='h264' for x in d['streams'])" 2>>"$WORK/hls.err"; then
      record "HLS probe" PASS
    else record "HLS probe" FAIL "$(tail -1 "$WORK/hls.err")"; fi
    dump_check "HLS dump-events (--fast)" "$URL" "s['video_frames']>=140" --fast
    OUT="$WORK/hls_rec"; mkdir -p "$OUT"
    if "$CLI" --record "$URL" --out "$OUT" --duration 3 --file hls >"$WORK/hls_rec.json" 2>"$WORK/hls_rec.err" && \
       pycheck "$WORK/hls_rec.json" "not d['raw_mode'] and d['bytes_written']>100000 and d['current_file'].endswith('.ts')" 2>>"$WORK/hls_rec.err"; then
      record "HLS record (remux)" PASS
    else record "HLS record (remux)" FAIL "$(tail -1 "$WORK/hls_rec.err")"; fi
    kill "$HTTPPID" 2>/dev/null; wait "$HTTPPID" 2>/dev/null
  else
    record "HLS probe" FAIL "hls generation failed"
  fi

  # --- RTMP (ffmpeg as a listening RTMP server)
  P=$(free_port)
  "${FF[@]}" -re -stream_loop 1 -i "$MEDIA/h264_aac.mp4" -c copy -f flv -listen 1 "rtmp://127.0.0.1:$P/live/test" >/dev/null 2>&1 &
  SENDPID=$!; PIDS+=("$SENDPID")
  sleep 1
  if "$CLI" --dump-events "rtmp://127.0.0.1:$P/live/test" --duration 4 >"$WORK/rtmp.json" 2>"$WORK/rtmp.err" && \
     pycheck "$WORK/rtmp.json" "s['video_frames']>=30 and s['info']['container']['format_name']=='flv'" 2>>"$WORK/rtmp.err"; then
    record "RTMP play (ffmpeg -listen)" PASS
  else record "RTMP play (ffmpeg -listen)" FAIL "$(tail -1 "$WORK/rtmp.err")"; fi
  kill "$SENDPID" 2>/dev/null; wait "$SENDPID" 2>/dev/null
fi

# --- NDI (needs a build with the NDI SDK and the NDI runtime; ndi_send is the test source)
NDI_SEND="$BUILD_DIR/tests/ndi_send"
if [ -n "${SKIP_NDI:-}" ]; then
  record "NDI" SKIP "SKIP_NDI set"
elif [ ! -x "$NDI_SEND" ]; then
  record "NDI" SKIP "ndi_send not built (no NDI SDK)"
elif ! "$CLI" --ndi-list --ndi-wait 0 >/dev/null 2>"$WORK/ndi_avail.err"; then
  record "NDI" SKIP "$(tail -1 "$WORK/ndi_avail.err")"
else
  echo "== NDI tests"
  FFPROBE="$(dirname "$FFMPEG")/ffprobe"; [ -x "$FFPROBE" ] || FFPROBE=ffprobe
  NDINAME="STRATA-TEST-$$"
  "$NDI_SEND" --name "$NDINAME" --seconds 60 >/dev/null 2>"$WORK/ndi_send.err" &
  NDIPID=$!; PIDS+=("$NDIPID")
  "$CLI" --ndi-list --ndi-wait 4 >"$WORK/ndi_list.txt" 2>"$WORK/ndi_list.err"
  NDIFULL="$(grep -F "($NDINAME)" "$WORK/ndi_list.txt" | head -1 | cut -f1)"
  if [ -n "$NDIFULL" ]; then
    record "NDI discovery (--ndi-list)" PASS "$NDIFULL"
    NDIURL="ndi://$NDIFULL"
    if "$CLI" --probe "$NDIURL" --json >"$WORK/ndi_probe.json" 2>"$WORK/ndi_probe.err" && pycheck "$WORK/ndi_probe.json" \
       "d['container']['format_name']=='NDI' and $V['width']==1280 and $V['height']==720 and abs($V['avg_frame_rate']-25)<0.01 and d['streams'][1]['channels']==2 and d['streams'][1]['sample_rate']==48000" 2>>"$WORK/ndi_probe.err"; then
      record "NDI probe 1280x720p25 + 2ch" PASS
    else record "NDI probe 1280x720p25 + 2ch" FAIL "$(tail -1 "$WORK/ndi_probe.err")"; fi
    dump_check "NDI play 5 s (frames, timecode)" "$NDIURL" \
      "s['video_frames']>=100 and s['audio_frames']>=100 and s['stats']['video_frames_decoded']>=100 and any(e['type']=='timecode' for e in events) and any(e['title'].startswith('NDI connected') for e in events) and s['meters']['channels']==2 and abs(s['meters']['peak_db'][0]+20)<1" --duration 5
    OUT="$WORK/ndi_rec"; mkdir -p "$OUT"
    if "$CLI" --record "$NDIURL" --out "$OUT" --duration 5 --file ndi.mkv >"$WORK/ndi_rec.json" 2>"$WORK/ndi_rec.err" && \
       pycheck "$WORK/ndi_rec.json" "not d['raw_mode'] and d['file_count']==1 and d['bytes_written']>100000 and d['current_file'].endswith('.mkv')" 2>>"$WORK/ndi_rec.err" && \
       "$FFPROBE" -v error -show_entries stream=codec_name,width,height,channels -show_entries format=duration -of json "$OUT/ndi.mkv" >"$WORK/ndi_rec_probe.json" 2>>"$WORK/ndi_rec.err" && \
       pycheck "$WORK/ndi_rec_probe.json" "d['streams'][0]['codec_name']=='ffv1' and d['streams'][0]['width']==1280 and d['streams'][1]['codec_name']=='pcm_f32le' and d['streams'][1]['channels']==2 and float(d['format']['duration'])>3.5" 2>>"$WORK/ndi_rec.err"; then
      record "NDI record 5 s (FFV1+PCM mkv)" PASS
    else record "NDI record 5 s (FFV1+PCM mkv)" FAIL "$(tail -1 "$WORK/ndi_rec.err")"; fi
  else
    record "NDI discovery (--ndi-list)" FAIL "test source $NDINAME not listed"
  fi
  kill "$NDIPID" 2>/dev/null; wait "$NDIPID" 2>/dev/null
fi

echo
echo "================ RESULTS ================"
FAILS=0; PASSES=0; SKIPS=0
for i in "${!NAMES[@]}"; do
  printf '%-36s %-5s %s\n' "${NAMES[$i]}" "${RESULTS[$i]}" "${NOTES[$i]}"
  case "${RESULTS[$i]}" in PASS) PASSES=$((PASSES+1));; FAIL) FAILS=$((FAILS+1));; SKIP) SKIPS=$((SKIPS+1));; esac
done
echo "-----------------------------------------"
echo "PASS: $PASSES  FAIL: $FAILS  SKIP: $SKIPS"
[ "$FAILS" -eq 0 ]
