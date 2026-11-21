# Strata Player — "Swiss Army Knife" video player & analyzer

## Context
TSE work needs one tool that can open any file or live feed (SRT/UDP/RTP TS, RTMP, HLS, RTSP, NDI), show what's inside (wrapper + essence), expose ancillary data (SCTE-35, timecode, captions, HDR), visualize video/audio quality, and dump the incoming stream byte-for-byte for troubleshooting. Today this takes VLC + MediaInfo + ffprobe + TSDuck + scopes. Goal: a single native app for macOS (.dmg), Linux (Ubuntu .deb, Rocky .rpm) and Windows 10/11 x64 (setup wizard installer). Internal LiveU use only → GPL FFmpeg build is acceptable.

Decisions made: **C++17/20 + Qt 6**, recording = **raw stream dump as-is**, inputs = **files, SRT/UDP/RTP TS, RTMP/HLS/RTSP, NDI**.

Project folder `/Users/alonrliveu.tv/Dev/strata-player` is empty (greenfield). Host has Homebrew + ffmpeg-full (arm64).

## Architecture
```
            ┌──────────── Input layer ────────────┐
 URL/file → │ FFmpeg avformat (file/srt/udp/rtp/  │──► Packet tap ──► Raw Recorder (byte dump)
            │ rtmp/hls/rtsp)   |  NDI SDK source   │        │
            └──────────────────────────────────────┘        ├──► Analyzer thread(s)
                                                            │     • Container/essence info
                                                            │     • TS parser (PSI/PIDs, CC errors, PCR)
                                                            │     • SCTE-35 decoder
                                                            │     • Side data: timecode, CEA-608/708, HDR, AFD
                                                            │     • Bitrate / GOP / frame stats
                                                            └──► Decoder (avcodec + hwaccel:
                                                                  VideoToolbox / VAAPI / D3D11VA / NVDEC)
                                                                     │
                                         ┌───────────────────────────┼────────────────────┐
                                    Video renderer (QRhi /     Video scopes (GPU)    Audio: playback (QtMultimedia/
                                    OpenGL, HDR tonemap)       waveform, vectorscope,  miniaudio) + meters (R128,
                                                               histogram, false color  true-peak, phase, spectrum)
```
Key choice: **own demux/decode pipeline on FFmpeg libs** (not libmpv). libmpv hides packets and side data; we need per-packet access for SCTE-35, TS analysis and raw recording. Playback clock/A-V sync written once in `core/` (ffplay.c is the reference design).

## Repo layout (proposed)
```
strata-player/
  CMakeLists.txt, CMakePresets.json, vcpkg.json (or conan)
  src/core/        MediaSource (abstract), FFmpegSource, NdiSource, PacketBus, Clock, Decoder
  src/record/      RawRecorder (TS byte dump; for RTMP/HLS/NDI: remux-copy fallback, since no raw TS exists)
  src/analysis/    StreamInfo, TsAnalyzer (TR 101 290 P1/P2 subset), Scte35Parser, AncillaryExtractor, Stats
  src/render/      VideoWidget (QRhi), ScopeRenderer (compute shaders), AudioMeters
  src/ui/          MainWindow, dockable panels: Info tree, Ancillary timeline, Scopes, Audio, Event log
  third_party/     NDI SDK headers (runtime loaded dynamically)
  packaging/       macos/ (macdeployqt + create-dmg, codesign/notarize), linux/ (CPack DEB + RPM),
                   windows/ (windeployqt + Inno Setup wizard script, signtool)
  tests/           GoogleTest + sample media (SCTE-35 TS, 608 captions, timecode MXF)
  .github/ or .gitlab-ci.yml  build matrix: macOS arm64/x86_64, Ubuntu 22.04/24.04, Rocky 9, Windows x64 (MSVC 2022)
```

## UI layout (per mockups shown in chat)
- Top bar: source URL/file field, live/duration badge, REC badge with size, settings.
- Main window: video (overlays: timecode, SCTE-35 event badge, CC text, format string) + right dock Inspector (Wrapper / Video / Audio / Data sections, copy button) + ancillary Timeline (SCTE-35 spans, captions, bitrate sparkline, CC-error ticks) + bottom scopes row (waveform, vectorscope, histogram, audio meters with LUFS-I / dBTP).
- Views as tabs: Player · TS analyzer (PID table, TR 101 290 P1/P2, SCTE-35 decoded tree + hex) · Ancillary log · Graphs · Report (export JSON/text for tickets).
- All panels are dockable Qt widgets so users can rearrange/hide them.
- Raw recorder: byte-exact dump, file split by size, **pre-roll ring buffer (default 60 s)** so a glitch already seen is captured when REC is pressed.

## Feature milestones
**M1 — Player + Inspector (foundation)**
- Open file/URL dialog with history; FFmpegSource for all protocols; hw decode; A/V sync; seek for files.
- Info panel: container (format, duration, bitrate, programs), per-stream codec/profile/level, resolution, frame rate, scan type, chroma, bit depth, color primaries/transfer/matrix, audio layout/sample rate. Export as JSON/text (for tickets).
- Raw recorder: for SRT/UDP/RTP, write received TS bytes unmodified (custom AVIOContext tap); start/stop, file splitting, timestamped names.

**M2 — Ancillary data**
- SCTE-35 (from TS data PID): splice_insert, time_signal, segmentation descriptors → event list + markers on the timeline.
- Timecode (SEI pic_timing, GOP TC, MXF/MOV tmcd) overlay; CEA-608/708 caption decode + overlay; HDR10 metadata, AFD, bar data.
- TS view: PID table, PSI tables, CC errors, PCR jitter, per-PID bitrate.

**M3 — Visualizations**
- GPU scopes: luma/RGB waveform & parade, vectorscope, histogram, false color, zebra.
- Audio: per-channel peak/RMS, EBU R128 (libebur128), true-peak, phase/goniometer, spectrum.
- Graphs: bitrate over time, GOP structure (I/P/B frame sizes), frame timing/drops.

**M4 — NDI + polish**
- NdiSource via NDI SDK (dynamic load of libndi; user installs NDI Runtime). Source discovery list. Recording for NDI = save to MOV/MKV (no "raw" equivalent).
- Session save, multi-window, keyboard shortcuts, snapshots (PNG with burned-in info).

## Dependencies
Qt 6.8 LTS (Widgets, Rhi, Multimedia), FFmpeg 7.x built GPL with libsrt, librist, libzvbi, x264/x265 not needed for decode (dav1d, libvpx yes), libebur128, NDI SDK 6, spdlog, nlohmann/json, GoogleTest. FFmpeg bundled in app (Rocky lacks patent codecs in base repos).

## Packaging
- macOS: universal or arm64 build → `macdeployqt` → bundle FFmpeg dylibs → codesign + notarize (needs LiveU Apple Developer ID) → `create-dmg`.
- Ubuntu: CPack DEB, Qt + FFmpeg bundled under `/opt/strata-player` (avoids distro Qt/FFmpeg version mismatch).
- Rocky 9: CPack RPM, same bundling approach; built in Rocky container in CI.
- Windows 10/11 x64: MSVC 2022 build, FFmpeg + deps via vcpkg (or prebuilt GPL shared FFmpeg), `windeployqt` → **Inno Setup wizard installer** (`StrataPlayer-Setup-x.y.z.exe`): welcome → license → install folder → components (NDI support, desktop shortcut, file associations for .ts/.mxf/.mp4/.mov/.mkv, `srt://` URL handler) → install → launch. Bundles the VC++ runtime, registers an uninstaller in Add/Remove Programs, and supports per-user (no admin) or all-users installs. Signed with `signtool` (needs a LiveU code-signing cert, otherwise SmartScreen warns). Rendering uses the QRhi D3D11 backend, and hardware decode uses D3D11VA, with NVDEC/QSV where available.
- Platform code kept behind small interfaces (hwaccel selection, file paths, network interface listing for multicast) so Windows doesn't fork the codebase.

## Verification
- Unit tests: Scte35Parser vs known payloads (SCTE spec examples), TsAnalyzer vs TSDuck output on same files.
- Integration: `ffmpeg -re ... -f mpegts srt://...` local SRT/UDP senders (incl. SCTE-35 sample TS) → play, record, and `cmp` recorded dump vs source bytes.
- Compare Info panel against `ffprobe -show_streams -show_format` and MediaInfo on a media corpus (MP4, MOV ProRes, MXF XDCAM, HEVC 10-bit HDR TS, AV1 MKV).
- Install .dmg on a clean Mac, .deb on Ubuntu 24.04 VM, .rpm on Rocky 9 VM, and run the setup wizard on a clean Windows 11 VM (both per-user and all-users, then uninstall); play an SRT feed on each.

## Execution with subagents (per user request)
I (main session, Opus) own architecture, the interfaces between modules, integration and review. Work is split into subagents whose files don't overlap. Each gets a narrow brief that names the interface headers it must code against.

| Work | Model | Why |
|---|---|---|
| Core pipeline: FFmpegSource, PacketBus, Clock/A-V sync, Decoder + hwaccel, RawRecorder AVIO tap | **Opus** | Threading, timing and FFmpeg API subtleties; bugs here are costly |
| TS analyzer, SCTE-35 parser, TR 101 290 checks, ancillary extraction | **Opus** | Bit-level spec work; must be exact |
| GPU scopes (QRhi shaders), audio meters (libebur128) | **Sonnet** | Well-defined maths, moderate complexity |
| Qt UI panels: Inspector, Timeline, PID table, Report export, dock layout | **Sonnet** | Volume of straightforward widget code |
| NDI source (dynamic libndi load) | **Sonnet** | SDK-guided, self-contained |
| Packaging: CMake/CPack DEB+RPM, macdeployqt + DMG, Windows Inno Setup wizard + windeployqt, CI matrix, Rocky/Ubuntu Dockerfiles | **Sonnet** | Config-heavy, well documented |
| Windows portability pass (MSVC warnings, D3D11VA hwaccel path, path/Unicode handling) | **Sonnet**, Opus review | Mostly mechanical, with a few sharp edges |
| Unit tests + sample-media generation scripts (ffmpeg commands for SCTE/CC/TC test files) | **Sonnet** | Routine but needs care |
| Lookups: API docs, spec tables, dependency versions, codebase searches | **Haiku** (Explore) | Cheap, read-only |
| Independent code review of each milestone before merge | **Opus** reviewer | Fresh, unanchored read |

Flow per milestone: I write the shared headers (`MediaSource`, `PacketBus`, `AnalysisEvent`, `FrameSink`) first. Then I launch the independent subagents in parallel, each in its own git worktree. I merge, build and run the verification steps, then run an Opus review pass, and fix what it finds before moving on.

## Autonomous run: work through M1 to M4 without stopping, testing at every step
- **Setup:** `brew install qt cmake ninja libebur128 create-dmg googletest spdlog nlohmann-json`. ffmpeg-full and srt are already installed. Docker is available for the Linux builds. Then `git init` and commit after each green step.
- **Test gate after every module, not just every milestone:** build, run the unit tests, and run the integration script. That script uses local ffmpeg to send SRT/UDP/RTMP feeds with SCTE-35, CEA-608 and timecode, then checks the app headless (`--probe`, `--record`, `--dump-events` CLI modes added for exactly this) and verifies the GUI with screenshots. A gate that fails gets fixed before the next module starts.
- **Linux:** build and test inside Docker containers for Ubuntu 24.04 and Rocky 9, and produce the .deb and .rpm there, then install them in fresh containers and run the headless tests.
- **macOS:** build the .app and .dmg, mount the DMG, and launch from it.
- **Windows:** this Mac can't build or run it locally. I'll write the MSVC/vcpkg build, the Inno Setup script and a Windows CI job, and keep the code portable. Actually building and testing it needs a Windows machine or a CI runner (GitHub Actions / GitLab). I'll report that step as unverified unless one is available.
- **NDI:** the NDI SDK must be downloaded from ndi.video, which requires accepting its license. I'll ask you to do that, and meanwhile build NDI support behind a runtime-load check so everything else proceeds. Without the SDK, NDI stays untested.
- **Signing:** an Apple Developer ID and a Windows code-signing cert are LiveU's. Builds stay unsigned (ad-hoc on Mac) until you supply them.
- I only stop early for the items above that need you. Everything else continues to the end, with a final report listing what passed and what's unverified.

## First implementation step (once approved)
`git init`, CMake + Qt 6 skeleton, FFmpegSource + decoder + video widget playing a local file and an SRT URL, plus the Info panel — i.e. M1.
