# Per-client verification record

Date: 2026-12-13 · Machine: CachyOS (rolling, kernel 7.3.7-2-cachyos), this repo `linux` branch.
Method: loopback first, then each client launched through the *installed*
wrapper (`~/.local/share/waydrover/waydrover`) on a virtual X display
(Xvfb `:99`; the owner's Wayland session untouched, temp profiles for
Electron clients). Evidence per launch: process alive, `/proc/<pid>/cmdline`,
`/proc/<pid>/environ` where not scrubbed, `drover.so` in `/proc/<pid>/maps`,
shim log lines in `~/.local/share/waydrover/waydrover.log`.

## Loopback self-test — PASS

`ctest` (2/2): core unit tests (82 checks) + shim integration with three
phases — positive (receiver sees exactly `drover-packet.bin` contents,
`0x00`, `0x01`, payload, payload; fires once), wrong-`WAYDROVER_EXE`
(gating: plain payloads only), fake `--type=zygote` argv (plain only).

## Status table

| Client | Launch via wrapper | `--proxy-server` (encoded) | Preload/gating evidence | UDP trick in real voice call |
|---|---|---|---|---|
| Discord Phoenix (raw) | ✅ Works | ✅ `http://user:p%40ss@127.0.0.1:1080` in cmdline; dead-proxy launch showed gateway "Reconnecting" (flag honored) | ✅ environ `LD_PRELOAD`, `WAYDROVER_EXE`, `WAYDROVER_TRIGGER=74`; shim log `exe=…/discord-phoenix`; screenshot: logged-in UI | ⚠️ **Not tested** — no voice join performed (see below) |
| Phoenix via Sunbird | ✅ Works | (not retested with dummy proxy; same argv path as raw) | ✅ `LD_PRELOAD=libphoenix.so:drover.so`, both in maps, `WAYDROVER_EXE=…/discord-phoenix` (gate parsed from Sunbird script), log `[phoenix INFO] access gate: open`; screenshot logged-in | ⚠️ **Not tested** (as above) |
| Vesktop 1.7.2-1 (AUR) | ✅ Works | ✅ encoded proxy + preserved `--enable-low-end-device-mode --js-flags=…` in main cmdline | ✅ maps in all processes; shim active in main/gpu/network-service (log lines); renderer: `drover.so` mapped but no log line (sandboxed renderer cannot open log/config paths inside its chroot — activation there is **unproven**) | ⚠️ **Not tested**; trigger=`first` is experimental |
| Equibop 3.3.6-1 (AUR) | ✅ Works | ✅ encoded proxy in real binary cmdline (via `/usr/bin/equibop` wrapper) | ✅ same pattern as Vesktop; basename gating matched wrapper→`/usr/lib/equibop/equibop` | ⚠️ **Not tested** (as above) |
| Discord stable/Canary/PTB (native) | — Not present on this machine | — | — | — |
| Discord Flatpak / Snap | — Not present; sandbox blocks host `LD_PRELOAD` by design — detected-and-skipped, not claimed | — | — | — |
| LegCord/GoofCord/Dorion | — Not present | — | — | — |

"Works" above means: starts through the wrapper, stays alive, proxy flag
delivered (where tested), shim loaded/gated correctly. It does **not**
mean voice was proven.

## Voice-call test — not performed, explicitly

No voice join was done during verification: joining a real channel with
the owner's account (audible/visible to friends) is a real-world action
that needs the owner present. The shim log therefore contains zero
`udp: first datagram` trigger lines from real clients. To test:
launch from the menu (entries are installed), join any voice channel,
then check `grep "udp: first datagram" ~/.local/share/waydrover/waydrover.log` —
a line per voice socket proves the trick fired in that client.
Note: `drover-packet.bin` was absent on this machine during verification
(shim sends `0x00`+`0x01` only); place the real packet next to
`waydrover.ini` for a faithful test.

## Bug found & fixed during verification (Electron zygote)

Vesktop/Equibop initially died with `Zygote process exited prematurely`
when preloaded active (control without preload: fine; gated-out preload:
fine). Root cause: Chromium's zygote runs in its own PID namespace
(shim log showed `pid=1`) where `/proc/self/cmdline` resolves to the
namespace parent, so the gate misread argv and activated inside the
zygote. Fix: gate on constructor-captured in-memory `argv` (glibc init
`argc/argv`), lazy re-init after fork with no I/O or thread creation in
the atfork handler, and pass-through degradation if worker spawn fails.
Regression coverage: loopback `--type=zygote` phase + the per-client
launches above.

## Install/uninstall (real system, this machine)

`install --yes` installed overrides for all 4 detected clients with
per-file backups; Vesktop uninstall restored its original local
`.desktop` verbatim (diff-clean) and reinstall re-applied it. Two
install bugs found by round-trip tests and fixed: backup pointer lost
on reinstall (uninstall would delete instead of restore), and Exec
passthrough args (`--enable-…`, `%U`) being erased by a reinstall after
an arg-losing detection — now recovered from the override/backup.
