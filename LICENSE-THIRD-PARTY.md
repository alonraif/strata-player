# Strata Player - third-party software notices

Strata Player is an internal LiveU tool. It is distributed together with the
open-source components listed below. Each component remains under its own
license; nothing here grants rights beyond those licenses.

IMPORTANT - GPL NOTICE: the FFmpeg libraries shipped with Strata Player are
built with `--enable-gpl` (and `--enable-version3`). The combined work is
therefore subject to the terms of the GNU General Public License. Strata
Player is for internal use; if it is ever distributed outside LiveU the
complete corresponding source code of Strata Player and of the bundled FFmpeg
build must be offered under the GPL.

| Component | Version | License | Source |
|---|---|---|---|
| FFmpeg (libavformat, libavcodec, libavutil, libswscale, libswresample) | 6.1 or newer | GPL v2+ / v3 (as configured) | https://ffmpeg.org |
| Qt 6 (Widgets, Multimedia, Concurrent, Svg, Gui, Core) | 6.4 or newer | LGPL v3 (dynamically linked) | https://www.qt.io |
| libsrt | 1.4 or newer | MPL 2.0 | https://github.com/Haivision/srt |
| librist | 0.2 or newer | BSD 2-Clause | https://code.videolan.org/rist/librist |
| dav1d, libvpx (optional decoders) | - | BSD 2-Clause | https://code.videolan.org/videolan/dav1d |
| libebur128 | 1.2 or newer | MIT | https://github.com/jiixyj/libebur128 |
| nlohmann/json | 3.10 or newer | MIT | https://github.com/nlohmann/json |
| Inter typeface (Regular, Medium, SemiBold; embedded) | 4.1 | SIL Open Font License 1.1 (resources/fonts/OFL-Inter.txt) | https://github.com/rsms/inter |
| JetBrains Mono NL (Regular, Medium; embedded) | 2.304 | SIL Open Font License 1.1 (resources/fonts/OFL-JetBrainsMono.txt) | https://github.com/JetBrains/JetBrainsMono |
| Lucide icons (subset of SVGs; embedded) | lucide-static 1.77.0 | ISC (resources/icons/LICENSE-lucide.txt) | https://lucide.dev |
| GoogleTest (tests only, not shipped) | - | BSD 3-Clause | https://github.com/google/googletest |
| NDI SDK / runtime (optional, not shipped) | 6 | Proprietary (NDI) - user installs the NDI Runtime from https://ndi.video | - |

NDI(R) is a registered trademark of Vizrt NDI AB.

## Qt (LGPL v3)

Qt is dynamically linked and may be replaced by the user with a compatible
build of the same major version. The Qt license texts are available at
https://www.qt.io/licensing and ship with the Qt installation.

## FFmpeg (GPL)

The exact FFmpeg configuration used by each package can be inspected with
`ffmpeg -buildconf` (Linux RPM and Windows/macOS bundles) or in the distro
package metadata (Ubuntu DEB uses Ubuntu's FFmpeg packages). Source:
https://ffmpeg.org/releases/ and https://launchpad.net/ubuntu/+source/ffmpeg.

The full GPL v3 text is available at https://www.gnu.org/licenses/gpl-3.0.txt.

## Fonts and icons (embedded via Qt resources)

Inter (Copyright The Inter Project Authors) and JetBrains Mono (Copyright The
JetBrains Mono Project Authors) are licensed under the SIL Open Font License,
Version 1.1; the full texts are in `resources/fonts/OFL-Inter.txt` and
`resources/fonts/OFL-JetBrainsMono.txt`. The fonts are embedded unmodified and
are not sold by themselves.

Lucide icons are licensed under the ISC License (Copyright Lucide Icons and
Contributors; parts derived from Feather, MIT, Copyright Cole Bemis); the full
text is in `resources/icons/LICENSE-lucide.txt`.
