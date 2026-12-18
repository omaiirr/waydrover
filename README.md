<p align="center">
  <img src="packaging/appimage/waydrover.png" width="112" alt="Waydrover icon">
</p>

<h1 align="center">Waydrover</h1>

<p align="center">
  Drover's UDP voice trick for Discord on Linux — per client, no root,<br>
  nothing installed system-wide.
</p>

<p align="center">
  <a href="https://github.com/omaiirr/waydrover/actions/workflows/build.yml"><img src="https://github.com/omaiirr/waydrover/actions/workflows/build.yml/badge.svg" alt="Build status"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-yellow.svg" alt="License: MIT"></a>
  <img src="https://img.shields.io/badge/Platform-Linux-blue" alt="Platform: Linux">
</p>

<p align="center">
  <img src="docs/screenshot.png" width="640" alt="Waydrover GUI">
</p>

Waydrover fixes Discord voice / Go Live on networks that block them: it launches
your Discord client with an optional proxy (`--proxy-server`) and a tiny
`LD_PRELOAD` shim that, before a voice socket's first datagram, sends a packet +
`0x00` + `0x01`, waits 50 ms, then releases the real datagram — the same trick
as Windows [Drover](https://github.com/hdrover/discord-drover).

- Phoenix (standalone + via Sunbird), Electron Discord/Canary/PTB, and
  Vesktop/Equibop-style clients (experimental)
- Install per client, a subset, or all — uninstall restores the original launcher
- Qt GUI + CLI in one binary; one shared proxy config, credentials encoded for you

> Already fixed by [zapret](https://github.com/bol-van/zapret)? Keep using it.
> Waydrover is the no-root, per-process alternative — don't stack both while testing.

## Install

- **AppImage** (Releases, glibc ≥ 2.35): `chmod +x Waydrover-x86_64.AppImage && ./Waydrover-x86_64.AppImage`
- **`.deb` / `.rpm`**: from the Releases page
- **Arch**: `makepkg -si` in `packaging/arch/`
- **From source**: needs CMake + Qt 6 dev files (`qt6-base` / `qt6-base-dev` / `qt6-qtbase-devel`), then `cmake -S . -B build && cmake --build build`

## Usage

**GUI** — run `waydrover` with no arguments. One card per detected client:
**Install & launch** first time, then **Launch** (or **Restart & launch** if
already running). The second button installs/uninstalls that client alone.
Proxy, trigger mode, packet file, delay and logging save automatically.

**CLI**

```bash
waydrover detect                     # list detected clients
waydrover run phoenix                # launch by client id (--exe PATH for a custom binary)
waydrover install --clients phoenix,vesktop   # subset (--yes for all, interactive picker by default)
waydrover uninstall --clients vesktop         # --purge also deletes ~/.local/share/waydrover
waydrover repair                      # re-apply entries a client updater reverted
waydrover watch                       # background self-repair watcher (auto-starts at login)
waydrover version
```

Add `--restart` when a client is already running (a second launch would hand
off to the un-preloaded instance).

**Self-repair.** Some clients update themselves on launch (or on boot) and
rewrite their `.desktop` and `~/.config/autostart` entries back to stock —
Sunbird does this, which silently drops Waydrover from the app menu and
starts the un-hooked client at login. Waydrover heals its entries
automatically:

- a lightweight background watcher (`waydrover watch`, installed as
  `~/.config/autostart/waydrover-watch.desktop`) checks every second and
  re-applies overrides within a moment of a client reverting them;
- `run` also re-applies during the session (every 2 s and on exit/SIGTERM),
  so closing the client or shutting down keeps the next launch hooked;
- the GUI repairs at startup and every 15 s; `waydrover repair` does it on
  demand.

Original launchers are backed up under `~/.local/share/waydrover/backups/`,
never next to the live entries (a backup left in `~/.config/autostart` is
itself treated as an autostart entry by systemd and would launch the stock
client at login). Older in-place backups are migrated automatically.

## Configuration

One shared `waydrover.ini` (`[drover]` section), written by the GUI:

```ini
proxy = http://127.0.0.1:1080   ; empty = direct (UDP trick only)
trigger = 74                    ; 74 = native clients, first = WebRTC clients, empty = per-client default
packet = drover-packet.bin      ; optional, sent before the first datagram
delay_ms = 50
```

Also: `exe`/`path` (manual binary), `client` (default id), `log`.
Precedence: command line > config > per-client default.

## Support

| | Clients |
|---|---|
| Native (`trigger=74`) | Discord Phoenix (raw + via Sunbird), Electron Discord stable/Canary/PTB |
| Experimental (`trigger=first`) | Vesktop, Equibop, LegCord, GoofCord, Dorion |
| Unsupported | Flatpak/Snap (sandbox blocks `LD_PRELOAD`), browser, Wine |

No voice? Join a channel, then check `waydrover.log` for an
`udp: first datagram` line. Details and per-client verification:
[`docs/VERIFICATION.md`](docs/VERIFICATION.md).

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"
ctest --test-dir build   # core tests + shim loopback
```

AppImage (`packaging/appimage/build-appimage.sh`, needs Docker), `.deb`/`.rpm`
(nfpm configs in `packaging/`) and the Arch package all build in CI on release.

---

Port of the Windows Drover idea by [hdrover](https://github.com/hdrover/discord-drover);
sibling of [phoenix-drover](https://github.com/omaiirr/phoenix-drover).
Not affiliated with Discord Inc. · [MIT](LICENSE)
