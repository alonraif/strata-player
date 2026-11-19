# LiveU Player

Video player and stream analyzer for LiveU engineers (internal tool). Plays files and live feeds (SRT, RIST, UDP, RTP, NDI)
through FFmpeg and shows what is inside: container and codec details, MPEG-TS structure (PIDs, TR 101 290), SCTE-35 events,
CEA-608/708 captions, timecode, HDR metadata, scopes (waveform, vectorscope, histogram) and audio loudness (EBU R128).
It can also record the received transport stream byte-exact. See `PLAN.md` for the design.

Targets: GUI `liveu-player` (macOS bundle "LiveU Player.app", Windows "LiveU Player.exe"), CLI `liveu-cli`
(headless `--probe`, `--record`, `--dump-events`), static libs `lpcore` / `lpanalysis`.

## Requirements

| Dependency | Version |
|---|---|
| C++20 compiler, CMake, Ninja, pkg-config | CMake >= 3.24 |
| Qt 6 (Widgets, Multimedia, Concurrent) | >= 6.4 (6.8 LTS recommended) |
| FFmpeg libs (avformat, avcodec, avutil, swscale, swresample) | >= 6.1, built with libsrt (+ librist for RIST) |
| nlohmann_json | >= 3.10 |
| libebur128 | any |
| GoogleTest | tests only |

NDI: download the NDI SDK from <https://ndi.video> (license acceptance required) and configure with
`-DLP_NDI_SDK_DIR=/path/to/NDI-SDK`. NDI is loaded at run time; users need the NDI Runtime installed. Without the SDK the
app builds and runs, NDI is simply unavailable.

FFmpeg is built GPL in all packages. See `LICENSE-THIRD-PARTY.md`.

## Build from source

### macOS (Apple Silicon)
```sh
brew install qt cmake ninja libebur128 create-dmg googletest nlohmann-json srt ffmpeg-full
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release     # finds Homebrew Qt and ffmpeg-full automatically
cmake --build build
open "build/src/app/LiveU Player.app"
```

### Ubuntu 24.04
```sh
sudo apt install build-essential cmake ninja-build pkg-config qt6-base-dev qt6-multimedia-dev libgl1-mesa-dev libvulkan-dev \
  libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev nlohmann-json3-dev libebur128-dev libgtest-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
```

### Rocky Linux 9
Qt6 is in AppStream/EPEL, but FFmpeg is not in the Rocky repos: build it (GPL, shared, with libsrt) first. The recipe is in
`packaging/linux/Dockerfile.rocky9`; the simplest route is to build inside that image (see Packaging).

### Windows 10/11 x64 (MSVC 2022 + vcpkg)
```powershell
git clone https://github.com/microsoft/vcpkg C:\vcpkg; C:\vcpkg\bootstrap-vcpkg.bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake
cmake --build build
```
Dependencies come from `vcpkg.json` (manifest mode).

## Tests
```sh
ctest --test-dir build --output-on-failure            # unit tests (GoogleTest)
QT_QPA_PLATFORM=offscreen ctest --test-dir build      # headless Linux/CI
tests/integration/run_all.sh                          # end-to-end: ffmpeg senders (SRT/UDP/...) -> liveu-cli / GUI screenshots
```

## Packaging

Everything lands in `out/` (git-ignored). The version is taken from `project(LiveUPlayer VERSION ...)` in `CMakeLists.txt`.

| Platform | Command | Result |
|---|---|---|
| macOS arm64 | `packaging/macos/build-dmg.sh` | `out/LiveU-Player-<ver>-arm64.dmg` |
| Ubuntu 24.04 | `packaging/linux/build-deb.sh` then `packaging/linux/test-install.sh deb` | `out/liveu-player_<ver>_<amd64\|arm64>.deb` |
| Rocky 9 | `packaging/linux/build-rpm.sh` then `packaging/linux/test-install.sh rpm` | `out/liveu-player-<ver>.<x86_64\|aarch64>.rpm` |
| Windows x64 | `powershell -File packaging\windows\build.ps1` | `out\LiveUPlayer-Setup-<ver>.exe` |

Linux builds run in Docker (native architecture by default; `PLATFORM=linux/amd64 packaging/linux/build-deb.sh` forces amd64).
The repo is mounted read-only; the build runs the full ctest suite and `cpack`, then `test-install.sh` installs the package in a
fresh `ubuntu:24.04` / `rockylinux:9` container and runs `liveu-cli --version`, `--probe` on a generated TS file, an `ldd` check, and
the GUI `--screenshot` in offscreen mode. Install layout: `/opt/liveu-player/{bin,lib}`, `/usr/bin/liveu-player` and
`/usr/bin/liveu-cli` symlinks, desktop entry and icon under `/usr/share`. The DEB uses the distro Qt6 and FFmpeg packages
(Ubuntu's FFmpeg includes SRT and RIST); the RPM uses distro Qt6 and bundles its own GPL FFmpeg in `/opt/liveu-player/lib`.

Install: `sudo apt install ./out/liveu-player_*.deb` or `sudo dnf install ./out/liveu-player-*.rpm` (needs EPEL for some FFmpeg deps).

### Signing
- macOS: without credentials the app is ad-hoc signed (works locally, Gatekeeper warns elsewhere). For distribution set
  `APPLE_DEV_ID="Developer ID Application: LiveU Ltd (TEAMID)"` and either `NOTARY_PROFILE=<keychain profile from
  xcrun notarytool store-credentials>` or `APPLE_ID` + `APPLE_APP_PASSWORD` + `APPLE_TEAM_ID`; the script signs with the hardened
  runtime, notarizes and staples the DMG.
- Windows: set `LP_SIGN_PFX` (+ `LP_SIGN_PASSWORD`) or `LP_SIGN_COMMAND` (full signtool command with `$f` as the file placeholder).
  Unsigned installers trigger SmartScreen warnings.
- Linux packages are unsigned.

### CI
`.github/workflows/build.yml` builds all four packages (macos-14, ubuntu-24.04, a Rocky 9 container build, windows-2022 with vcpkg
binary caching and Inno Setup via Chocolatey), runs the unit tests, and uploads the packages as artifacts (attached to the release
on `v*` tags). Signing secrets are optional, see the comments at the top of the file. If LiveU uses GitLab instead, `.gitlab-ci.yml`
has the equivalent jobs (it needs self-hosted macOS/Windows runners and a runner that can bind-mount the checkout into Docker).
