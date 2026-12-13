# Waydrover (Linux Drover) — Design

Date: 2026-12-13 · Status: approved by owner (stack / Phoenix mode / git / verification choices below)
Repo: standalone local repo on branch `linux` (no GitHub remote created yet). Windows `master` untouched (not present locally).

## Intent and why

Force Discord-family clients on Linux per-process, without root or system
changes: (a) pass `--proxy-server` with percent-encoded credentials, and
(b) replay the Windows Drover UDP trick — before the first 74-byte datagram
of each voice socket, send `drover-packet.bin` (if present), then `0x00`,
then `0x01`, wait 50 ms, then let the real datagram out. One shared
`[drover] proxy = ...` config for all clients.

## Survey (2026-12-13, CachyOS, verified)

- Phoenix standalone: `~/.local/opt/discord-phoenix/bin/discord-phoenix` (dynamic ELF).
- Phoenix via Sunbird: `~/.local/share/sunbird/sunbird` (shell launcher; prepends
  `libphoenix.so` via `LD_PRELOAD`, then execs the Phoenix binary above).
- Vesktop 1.7.2-1 (AUR): `/usr/bin/vesktop` → `/opt/vesktop/vesktop`; local
  `.desktop` carries extra flags. Equibop 3.3.6-1 (AUR): `/usr/bin/equibop` → `/usr/lib/equibop/equibop`.
- No native Discord stable/Canary/PTB, no Discord Flatpak/Snap, no
  LegCord/GoofCord/Dorion on this machine.
- Prior attempt (baseline commit): core tests + shim loopback pass, but
  real-client voice firing unproven (105 shim-load lines, 0 trigger lines),
  proxy credentials not encoded, no process gating, Sunbird entry merged away.

## Goals / non-goals / anti-goals

Goals: verified per-client launch through the wrapper (flag + preload
evidence); all/subset/individual install choice; per-client uninstall that
restores the backed-up `.desktop`; honest per-client status table.
Non-goals: system-wide proxying, Flatpak/Snap host preload (sandbox blocks
it), browser Discord, Wine builds.
Anti-goal: claiming a client works without evidence (voice firing in a real
call is only "proven" if the shim log shows it during an actual join).

## Approaches considered

A. **Keep & fix the Qt6/C++ Waydrover core + C shim (chosen).** Reuses
   detection, GUI tick-list + CLI numbered/`--clients` multi-select,
   desktop-entry install/uninstall, AppImage/nfpm/PKGBUILD packaging.
   CLI is the verified path; AppImage covers distros without Qt6.
B. Stdlib-only Python rewrite + C shim — rejected: discards working
   detection/tests/packaging for no functional gain.
C. Rust static binary + C shim — rejected: same rewrite cost as B, extra
   toolchain surface.

## Parts decided by the owner

- Stack: A (keep/fix Qt Waydrover).
- Phoenix: **both** entries — `phoenix` (raw binary, trigger 74) and
  `phoenix-sunbird` (Sunbird script, trigger 74, gate exe = the real
  `discord-phoenix` binary parsed from the script's `discord='…'` line).
- Electron clients (Vesktop/Equibop/…, trigger `first`): included, marked
  experimental in the status table until a voice join proves firing.
- Verification may launch/restart clients, but only on a virtual display
  (workspace/Xvfb), never on the owner's main monitor; temp profiles where
  a running instance would otherwise absorb the launch.

## Implementation changes over baseline

1. `normalizeProxy()`: percent-encode userinfo (keep valid `%XX`, encode
   `@ : / ? # space` etc.) so `--proxy-server` survives credential specials.
2. Shim: `/proc/self/exe` gating via `WAYDROVER_EXE` (set by launcher;
   basename-tolerant so wrapper scripts still match the real binary),
   skip `--type=zygote`/`--type=crashpad-handler` helpers, **lazy init**
   (constructor registers only `pthread_atfork`; config/log/worker start
   on first hooked call), worker thread with explicit 8 MiB stack.
3. Core: `phoenix-sunbird` classification + spec + `gateBinary` on
   Candidate (set in detection and `manualCandidate()`); stop merging the
   Sunbird entry into direct Phoenix; preserve `extraArgs` through
   merge/install (install tokens gain `-- <extraArgs>` after `--exe/--trigger`).
4. Tests: encoding/classification/dedupe unit checks; loopback integration
   gains a gating phase (wrong `WAYDROVER_EXE` and fake `--type=zygote`
   argv → plain payloads only, no trick).

## Verification contract (per client)

Loopback exact-sequence first. Then per client on a virtual display:
process alive, `/proc/<pid>/cmdline` shows `--proxy-server` when configured,
`/proc/<pid>/environ` shows `LD_PRELOAD` + `WAYDROVER_EXE`, shim log line
for that pid. Voice-call firing: only claimed if a real join produces a
`udp: first datagram` log line; otherwise stated as not tested.
Results recorded in `docs/VERIFICATION.md`.
