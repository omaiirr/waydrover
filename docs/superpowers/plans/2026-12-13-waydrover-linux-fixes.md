# Waydrover Linux Fix-ups Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement task-by-task in this session (owner-supplied method: phased implementation + verification in-session).

**Goal:** Percent-encoded proxy, gated lazy-init shim, dual Phoenix entries, preserved Exec args — each proven by tests, then per-client launch evidence on a virtual display.

**Architecture:** Existing Qt6 core (`src/app_core.*`, GUI+CLI in `src/main*`) + C `LD_PRELOAD` shim (`src/shim/waydrover.c`). Launcher sets `WAYDROVER_EXE` + `WAYDROVER_CONFIG`; shim gates on `/proc/self/exe`, lazily inits on first hooked send.

**Tech Stack:** C11 shim, Qt6 C++17, CMake/CTest, bash integration test.

**Spec:** `docs/superpowers/specs/2026-12-13-waydrover-linux-design.md`

## Global Constraints

- `[drover] proxy = ...` format unchanged; encoding happens only when building `--proxy-server=...`.
- Constructor installs no file I/O, no threads; gating via `WAYDROVER_EXE` env, unset = active (loopback/manual compatibility) except helper types.
- Never claim a client works without process/log evidence; voice firing requires a real join log line.

## Review Focus

- Proxy passwords containing `@`, `:`, spaces → must encode, must not break host parsing.
- Sunbird script launch → final `/proc/self/exe` is `discord-phoenix`, gating must use `gateBinary`, not the script name.
- Electron wrapper scripts (`/usr/bin/vesktop`) → basename gating must still match `/opt/vesktop/vesktop`.
- Helper processes (zygote/crashpad) inheriting `LD_PRELOAD` → must stay inactive, no log/thread spawn.
- Uninstall after multi-install → each client's original `.desktop` restored from its own backup.

---

### Task 1: Core fixes (proxy encoding, phoenix-sunbird, extraArgs, gateBinary)

**Files:** Modify `src/app_core.h`, `src/app_core.cpp`; Test `tests/test_core.cpp`
**Interfaces:** Produces `Candidate::gateBinary` (empty = use `binary`); `normalizeProxy()` encodes userinfo; `classifyClient({...sunbird...}) == "phoenix-sunbird"`; `buildLaunchPlan()` sets `WAYDROVER_EXE`/`DROVER_EXE`; install tokens append `--` + filtered `extraArgs`.

- [ ] Update/add unit checks (encoding, sunbird id, both-entries dedupe, extraArgs merge, manual sunbird gate parse); run → FAIL.
- [ ] Implement in `app_core`; run `ctest` core → PASS.
- [ ] Commit.

### Task 2: Shim gating + lazy init + worker stack

**Files:** Modify `src/shim/waydrover.c`, `tests/shim_receiver.c` (plain mode), `tests/run_shim_integration.sh` (gating phase)
**Interfaces:** Consumes `WAYDROVER_EXE` env from Task 1. Hooks pass through untouched when gated out.

- [ ] Extend loopback script: positive phase sets `WAYDROVER_EXE=<sender>`; negative phases (wrong exe, `--type=zygote` argv) expect plain payloads; run → FAIL on old shim.
- [ ] Implement gate + lazy init (constructor = atfork registration only) + 8 MiB worker stack; run `ctest` → PASS.
- [ ] Commit.

### Task 3: Install + per-client verification on virtual display

**Files:** Create `docs/VERIFICATION.md`; no code unless evidence forces a fix.
- [ ] Rebuild; `waydrover install --yes` (expect 4 entries); inspect desktop files; uninstall/reinstall Vesktop to prove backup restore.
- [ ] Per client (phoenix, phoenix-sunbird, vesktop-temp-profile, equibop): launch on virtual display (workspace MCP if reachable else Xvfb), capture pid/cmdline/environ/log/alive evidence; proxy-flag check with credentialed dummy proxy.
- [ ] Write status table (works / partially / not supported + why; voice = untested unless log line appears). Commit.
