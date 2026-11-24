## Running over SSH (no desktop)

On a Linux machine without a desktop (a lab server, a headless encoder box) the player can still show its window on
your own screen through X11 forwarding:

```sh
ssh -X user@server strata-player rtp://@239.1.1.1:5000     # -Y if -X is refused (trusted forwarding); add -C to compress
```

- **Your computer needs an X server.** Linux desktops already have one. macOS: install [XQuartz](https://www.xquartz.org)
  (log out and in once). Windows: run an X server such as VcXsrv or MobaXterm (built in), then use `ssh -X` from
  PowerShell/WSL or the MobaXterm terminal.
- **The server needs** `X11Forwarding yes` in `/etc/ssh/sshd_config` (then `systemctl reload sshd`) and `xauth` installed.
  The DEB/RPM packages pull `xauth` and the Qt xcb libraries in as dependencies.
- **Remote mode is automatic.** When `SSH_CONNECTION`/`SSH_CLIENT` is set and `DISPLAY` points at a host
  (`localhost:10.0`), the player switches to the software video view, shrinks the decoded picture to the video
  area size and shows at most 15 frames per second (Settings > Playback > *Remote display max fps*). A
  *Remote display* chip appears in the status bar. Audio meters, TS analysis, scopes data and recording still see
  every frame/packet; audio output is not forwarded (the server has no sound device, playback continues silently).
  Set `LP_REMOTE_DISPLAY=1` to force this mode (for example over VNC or a local test) or `LP_REMOTE_DISPLAY=0` to turn it off.
- For analysis without a window use `strata-cli` (`--probe`, `--record`, `--dump-events`).

Troubleshooting:

| Message / symptom | Cause and fix |
|---|---|
| `No display. To see the player over SSH connect with ssh -X ...` | You connected without forwarding. Reconnect with `ssh -X`. |
| `echo $DISPLAY` is empty after `ssh -X` | The server does not forward: set `X11Forwarding yes`, install `xauth`, check `ssh -v` for "X11 forwarding request failed". |
| `qt.qpa.xcb: could not connect to display` | Your X server is not running (start XQuartz/VcXsrv), or a firewall blocks it; try `-Y`. |
| `X11 connection rejected because of wrong authentication` | Stale `~/.Xauthority` or `xauth` missing on the server; remove the file and reconnect. |
| Sluggish picture | Add `-C`, lower *Remote display max fps*, or make the window smaller. |
