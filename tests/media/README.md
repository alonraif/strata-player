# Test media

Nothing in this directory is checked in except this README. Everything is generated.

## Unit tests (`tests/unit/core_*.cpp`)

`tests/unit/core_test_media.h` makes its own small clips with libavcodec/libavformat when the
suite starts (in `$TMPDIR/lp_core_tests/`), so `lp_core_tests` doesn't need the `ffmpeg` command
line tool:

| File | Content |
|---|---|
| `mpeg2_tc.ts` | MPEG-2 1280x720p25 + MP2 stereo, 2 s, GOP timecode `10:00:00:00` (`gop_timecode` encoder option), BT.709 tagged |
| `tc.mov` | MPEG-2 1280x720p25 in MOV, 1 s, `tmcd` track `01:02:03:04` |
| `six.mkv` | MPEG-2 640x360 at 29.97 + AAC 5.1, 1.5 s |

## Integration tests (`tests/integration/run_all.sh`)

The script writes its media to `tests/media/generated/` with the `ffmpeg` CLI (set `FFMPEG=` to
override; on macOS Homebrew's `ffmpeg-full` is used if it's there). A file that already exists is
reused unless you set `REGEN=1`.

| File | How it's made |
|---|---|
| `h264_aac_1080i.ts` | `testsrc2` 1920x1080i29.97 TFF (`setfield=tff`, `-flags +ildct+ilme`, x264 `tff=1`), 5 Mb/s CBR, BT.709 VUI, AAC stereo, `-muxrate 7M` (CBR TS with null packets). Used as the UDP/SRT/RTP source and as the SCTE-35 input. |
| `mpeg2_tc.ts` | MPEG-2 1080i29.97, 15 Mb/s, drop-frame GOP timecode `-timecode 10:00:00;00`, MP2 audio |
| `hevc_hlg.ts` | libx265 Main 10, 720p50, BT.2020 + ARIB STD-B67 (HLG) VUI, AAC |
| `hevc_hdr10.ts` | libx265 Main 10, 720p25, PQ, `hdr10=1`, mastering display + `max-cll=1000,400` SEI |
| `h264_aac.mp4` | libx264 720p29.97 + AAC, faststart. Also the source for the HLS and RTMP tests. |
| `prores_tc.mov` | `prores_ks` profile 3 (HQ) 1080p25 4:2:2 10-bit, `-timecode 01:00:00:00` (tmcd), PCM s24le |
| `xdcam_tc.mxf` | XDCAM HD422-like MPEG-2 4:2:2 1080i25 50 Mb/s in MXF OP1a, `-timecode 02:00:00:00`, PCM. Skipped if the ffmpeg build has no MXF muxer. |
| `av1.mkv` | AV1 640x360p30 (libsvtav1, or libaom-av1 as a fallback) + Opus |
| `cc.ts` | `gen_cc` (`tests/tools/gen_cc.cpp`): H.264 720p29.97 + AAC, 12 s, with CEA-608 CC1 pop-on captions in A/53 SEI. Every 4 s it shows "LIVEU TEST CAPTION", then "SECOND CAPTION 2" at +2 s, then clears at +3.5 s. |
| `scte35.ts` | `python3 tests/tools/make_scte35_ts.py h264_aac_1080i.ts scte35.ts --interval 2` (splice_insert OUT/IN + time_signal on PID 500) |

Live tests don't use any extra files. They stream `h264_aac_1080i.ts` or `h264_aac.mp4` over
loopback:

- **UDP**: a Python sender sends 1316-byte datagrams, paced to 7 Mb/s.
- **SRT**: ffmpeg `-re ... -f mpegts srt://...?mode=listener`.
- **RTP**: ffmpeg `-f rtp_mpegts`.
- **HLS**: ffmpeg `-f hls` into a temp dir, served by `python3 -m http.server`.
- **RTMP**: ffmpeg `-f flv -listen 1 rtmp://...` acts as the server.

### Notes

- ffmpeg can't put a timecode into an H.264 TS: libx264 writes no pic_timing timecode, and
  mpegts has no `tmcd`. So the TS timecode test uses MPEG-2 GOP timecode. S12M timecode from
  H.264/HEVC SEI is decoded the same way when a real encoder sends it.
- Regenerate everything with `REGEN=1 tests/integration/run_all.sh`.
