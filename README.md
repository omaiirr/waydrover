# Waydrover

**Drover's UDP voice trick, rebuilt for Linux — for any Discord client, with a proper GUI.**

![Waydrover GUI](docs/screenshot.png)

Waydrover forces Discord clients on Linux per-process, without root, drivers,
or system-wide changes:

- an `LD_PRELOAD` shim (`drover.so`) that, on the first datagram of a voice
  socket, sends the optional `drover-packet.bin`, then `0x00`, then `0x01`,
  waits, and lets the real datagram out — the same direct-mode trick as
  Windows Drover, which unblocks voice/Go Live on networks that block them;
- a native **Qt6 GUI** (with a CLI in the same binary for scripting/tests)
  that **detects** installed clients (Discord Phoenix, Electron
  Discord/Canary/PTB, Vesktop, Equibop, LegCord, GoofCord, Dorion), lets you
  **pick a binary path manually** when detection fails, and **installs
  desktop-entry overrides for a selected subset** of clients — tick only the
  clients you want, not one-or-all.

> Name: a quick GitHub search shows several repos already called
> `discord-drover-linux`, so this one is **Waydrover** — a drover for the
> Wayland-era Linux Discord.

If [zapret](https://github.com/bol-van/zapret) already fixes voice for you on
Linux, keep using it — it's the stronger system-wide tool. Waydrover is the
no-root, per-process alternative, and covers clients zapret strategies
weren't tuned for (e.g. Linux Phoenix, which can stay on RTC Connecting
under some zapret setups). Don't stack both at once while testing; try one,
then the other.

## Install

### AppImage (any distro)

```bash
chmod +x Waydrover-x86_64.AppImage
./Waydrover-x86_64.AppImage            # opens the GUI
```

The AppImage is built inside an Ubuntu 22.04 container, so it runs on
anything with **glibc ≥ 2.35** (Ubuntu 22.04+, Debian 12+, Fedora 37+,
Arch/CachyOS, …) — x86_64. It bundles Qt; no distro packages needed.
Rebuild it yourself with `packaging/appimage/build-appimage.sh`
(needs Docker), which produces `dist/Waydrover-x86_64.AppImage`.

### Native packages

- **Arch/CachyOS:** `makepkg -si` in `packaging/arch/` (adjust the source
  URL once the repo is published).
- **Debian/Ubuntu (`.deb`) / Fedora/RHEL/openSUSE (`.rpm`):** configs live
  in `packaging/nfpm-deb.yaml` / `nfpm-rpm.yaml`; build with
  [nfpm](https://nfpm.goreleaser.com/) after a CMake build:
  `nfpm package -f packaging/nfpm-deb.yaml -t dist/`
- **Any other distro:** build from source (below) — the supported fallback
  for the hundreds of distros there is no per-distro package for. A Flatpak
  of Waydrover itself is deliberately not offered: a sandboxed Waydrover
  cannot `LD_PRELOAD` host-installed clients, which is the whole point.

### From source

Dependencies: CMake, a C/C++ compiler, Qt 6 base development files
(`qt6-base` on Arch, `qt6-base-dev` on Debian/Ubuntu, `qt6-qtbase-devel`
on Fedora).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j"$(nproc)"
ctest --test-dir build            # core + shim integration tests
sudo cmake --install build        # optional system install
```

## Usage

### GUI (primary interface)

Launch `waydrover` with no arguments. The window is intentionally simple
(one client picker, one big button):

1. Pick your Discord client from the detected list (Phoenix is preselected
   when present), or use **“Choose a different client binary…”** for any
   binary detection missed.
2. Hit the big button — **“Install & launch …”** the first time (writes a
   per-user desktop-entry override in `~/.local/share/applications/`,
   copies Waydrover's files to `~/.local/share/waydrover/`, backs up any
   pre-existing local entry), then just **“Launch …”** afterwards.
3. Join a voice channel. Done.

Secondary actions live below the main button: **Install for other
clients…** opens a tick-list to install Waydrover for a subset of clients
at once, **Uninstall** removes it for the selected client, and **Refresh**
re-runs detection. Proxy, trigger mode, packet file, delay and logging are
under **Advanced settings**; distro/glibc/shim diagnostics and the live
`waydrover.log` tail are under **Diagnostics & log**. Settings persist to
`waydrover.ini`.

### CLI (same binary, for scripting)

```bash
waydrover detect                          # list detected clients
waydrover run                             # interactive picker (or manual path)
waydrover run phoenix                     # by client id
waydrover run --exe /path/to/binary       # explicit path, skips detection
waydrover run --pick                      # file-picker dialog for the path
waydrover run --proxy socks5://u:p@127.0.0.1:1080 vesktop
waydrover run --restart phoenix           # stop a running instance first

waydrover install                         # interactive multi-select (e.g. 1,3)
waydrover install --clients phoenix,vesktop   # subset by id
waydrover install --exe /path/to/binary       # manual path, no detection
waydrover install --yes                   # all detected clients
waydrover uninstall                       # remove all Waydrover entries
waydrover uninstall --clients vesktop     # just one
waydrover uninstall --purge               # also delete ~/.local/share/waydrover
```

Add `--restart` when a client is already running: a second launch would
otherwise hand off to the running, un-preloaded instance.

## Configuration (`waydrover.ini`)

```ini
[drover]
exe = /home/you/.local/opt/discord-phoenix/bin/discord-phoenix
client = phoenix
proxy = http://127.0.0.1:1080
trigger = 74
packet = drover-packet.bin
delay_ms = 50
log = 1
```

| Key | Meaning |
|---|---|
| `exe` / `path` / `binary` | Client binary path (overrides detection) |
| `client` | Default client id to launch |
| `proxy` | Passed as `--proxy-server=...`; empty = direct mode |
| `trigger` | `74` = fire on Discord's 74-byte native discovery datagram; `first` = fire on the first UDP datagram of each socket (experimental WebRTC mode) |
| `packet` | Optional file sent before the first datagram; re-read for every new voice connection |
| `delay_ms` | Pause after the injected bytes (default 50) |
| `log` | Write `waydrover.log` next to the config (default on) |

Precedence: command line > config file > detected client's default trigger.

## Support matrix

### Distros

| Tier | What | Covers |
|---|---|---|
| Universal | AppImage (glibc ≥ 2.35, x86_64) | Ubuntu 22.04+, Debian 12+, Fedora 37+, Arch, … |
| Native packages | Arch `PKGBUILD`, `.deb`/`.rpm` via nfpm | Arch-family, Debian-family, Fedora-family |
| Source | CMake build | Any distro with Qt6 dev files |

### Clients

| Tier | Clients | Notes |
|---|---|---|
| A — native stack | Discord Phoenix (Linux, raw binary **and** via-Sunbird entries), Electron Discord/Canary/PTB | `trigger=74`, same wire pattern as Windows Drover |
| B — experimental | Vesktop, Equibop, LegCord, GoofCord, Dorion (native builds) | `trigger=first`; WebRTC first packets differ from native clients, so this is best-effort. The shim gates on constructor-captured `argv` (not `/proc/self/cmdline`, which is unreliable in Chromium's PID namespace) and never activates in zygote/crashpad helpers. Sandboxed renderer processes cannot open the config/log/packet paths inside their chroot, so in-renderer activation depends on env-provided trigger and may miss `drover-packet.bin` |
| C — unsupported | Flatpak clients, Discord in a browser, Wine builds | Flatpak's sandbox blocks host `LD_PRELOAD`; use the native package |

Per-client launch/verification evidence (and its limits — notably, no
real voice-join test yet) is recorded in `docs/VERIFICATION.md`.

Detection sources: desktop entries in XDG applications dirs, `PATH`, and
well-known install paths (including Sunbird/`libdiscord` Phoenix entries,
with direct Phoenix binaries preferred over the Sunbird launcher).
If detection misses your client, `--exe` / the manual-path picker is the
supported fallback.

Notes & edge cases:

- Paths containing spaces work: `ld.so` splits `LD_PRELOAD` on whitespace,
  so when the shim path contains a space or colon the launcher copies it
  to a whitespace-free cache path automatically.
- Only dynamically linked clients can be preloaded; statically linked
  binaries and `io_uring`-based senders are invisible to the shim (check
  `waydrover.log` after joining voice — a `udp: first datagram` line means
  the trick fired).
- Go Live/screenshare uses the same media path as voice, so the trick
  applies per media socket.

## How it works

```
waydrover (Qt GUI / CLI)
  └─ detects clients, builds env: LD_PRELOAD=drover.so WAYDROVER_CONFIG=…
       └─ execs the client binary
            └─ drover.so interposes libc send/sendto/sendmsg/sendmmsg
                 └─ worker thread: packet + 0x00 + 0x01, delay, release
```

The shim (`src/shim/waydrover.c`) interposes libc send calls and hands off
to a worker thread — no file I/O or logging on the caller's thread. The
shared core (`src/app_core.*`) implements detection, config, install and
launch once, used by both the GUI and the CLI. TCP proxying is left to the
clients' native `--proxy-server` support.

## Project layout

```
src/shim/waydrover.c     LD_PRELOAD shim
src/app_core.{h,cpp}     detection / config / install / launch (shared)
src/mainwindow.{h,cpp}   Qt GUI
src/main.cpp             GUI + CLI entry point
tests/                   core unit tests + shim integration test
packaging/               AppImage (Docker, glibc 2.35), nfpm deb/rpm, Arch PKGBUILD
.github/workflows/       build + test + AppImage + packages (on publish)
docs/screenshot.png
```

## Tests

```bash
cmake -S . -B build && cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

Unit tests cover detection/classification, selection parsing, desktop
entry rewriting, and manual-path handling. The integration test runs a
UDP sender under the shim and asserts the exact datagram sequence
(packet, `0x00`, `0x01`, payload, payload — trick fires once only).

## Credits

Linux port of the idea behind [Discord Drover](https://github.com/hdrover/discord-drover)
by hdrover, and sibling of [phoenix-drover](https://github.com/omaiirr/phoenix-drover)
(the Windows Phoenix fork). Not affiliated with Discord Inc.

## License

MIT — see `LICENSE`.
