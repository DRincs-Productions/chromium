# Roves changes to Chromium

This branch (`roves/154.0.8037.98`) customizes Chromium for the
[Roves](https://github.com/DRincs-Productions/roves) game player, which embeds
Chromium through CEF and the Rust bindings of
[tauri-apps/cef-rs](https://github.com/tauri-apps/cef-rs).

- **Base:** Chromium tag `154.0.8037.98` (`b859317bf1`), the version used by CEF
  branch `8037` at `14c5a089e` (CEF `154.0.34+g14c5a08`), which is the binary
  distribution consumed by cef-rs `154.5.0`.
- **Goal:** remove what a Roves game never uses (smaller download, less RAM,
  faster startup), without changing the CEF C API, so cef-rs keeps working.
- **One commit per change.** Each entry below names its commit subject; the
  exact diff is in git history. To move to a new Chromium/CEF version, rebase
  this branch onto the new tag and update this file.

## What Roves needs (do not remove)

Collected from `support/cef-windows-player` in the Roves repository.

- One game document per window, loaded from a loopback origin; no tabs, popups,
  iframes as a requirement, no navigation away from the game.
- GPU rendering: WebGL/WebGL2, WebGPU (Dawn), Graphite/Skia; ANGLE on Windows.
  The player enables `enable-features=<Graphite fast shaders>`.
- Media: Web Audio, `<audio>`/`<video>` playback.
- Storage: IndexedDB, localStorage, Cache API (game saves).
- Input: keyboard, mouse, wheel, gamepad, IME.
- **DevTools protocol (CDP)**: the player calls `send_devtools_message` during
  page startup (`page_init.rs`) and for the optional MCP bridge (`mcp.rs`:
  `Page.captureScreenshot`, `Runtime.evaluate`, `Runtime.callFunctionOn`). The
  protocol backend must stay; the DevTools *frontend UI* is a removal candidate.

## Constraints found in CEF

`cef/BUILD.gn` asserts these features, so turning them off also needs a change
in the CEF repository, not only GN args:
`enable_print_preview`, `enable_widevine`, `enable_rlz` (with
`enable_cdm_host_verification`/`enable_cdm_storage_id` on Windows and macOS),
`toolkit_views`.

## Changes

### 1. DEPS: skip test and benchmark checkouts

Commit: `DEPS: skip test and benchmark checkouts for Roves`

- `checkout_configuration` defaults to `"small"` (an official Chromium mode,
  "skip things not strictly needed to build chromium"). This turns off
  `checkout_gpu_meet_effects` (GPU test videos/bundles) and
  `checkout_press_benchmarks` (JetStream, Speedometer ×5).
- Removed entries not gated by any variable: `chrome/test/data/perf/canvas_bench`,
  `chrome/test/data/perf/frame_rate/content`, `chrome/test/data/xr/webvr_info`,
  `third_party/crossbench`, `third_party/crossbench-web-tests`,
  `third_party/webpagereplay` (and its `recursedeps` entry), `third_party/perl`,
  and the `apache_win32` download hook.
- **Why it is safe:** none of these paths is a GN target. They only appear as
  `data` strings of test/perf targets (`tools/perf`, `chrome/test`, the Blink
  web test runner in `//BUILD.gn`), which GN does not check at `gn gen` time and
  which a CEF build never compiles. `third_party/catapult` was kept on purpose:
  25 build files reference its targets.
- **Checked:** `DEPS` parses with depot_tools `gclient_eval` (443 deps, 61
  hooks). With all 116 CEF patches applied (0 failed), CEF's
  `tools/gclient_hook.py` runs `gn gen` successfully for `Debug_GN_x64`
  (34117 targets) and `Release_GN_x64` (34122 targets).
- **Effect:** ~3.0 GB less checkout on disk (JetStream 725 MB, perl 617 MB,
  meet_effects 609 MB, Speedometer 419 MB, webpagereplay ~229 MB, webvr_info
  185 MB, crossbench-web-tests 151 MB, canvas_bench 39 MB, apache-win32 18 MB,
  frame_rate 14 MB, crossbench 11 MB) and a faster `gclient sync`. No effect on
  the shipped binaries.

## Local build environment (Windows, not part of the branch)

How `gn gen` was run on the development PC; nothing here is committed.

- `DEPOT_TOOLS_WIN_TOOLCHAIN=0` (no Google-internal toolchain).
- `vs2026_install=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools`:
  `build/vs_toolchain.py` only looks for VS 2026 under `%ProgramFiles%`.
- Chromium 154 hard-codes Windows SDK `10.0.28000.0` (`SDK_VERSION` in
  `build/vs_toolchain.py` and `build/toolchain/win/setup_toolchain.py`). The PC
  has `10.0.26100.0`, so for `gn gen` only both constants were switched locally
  (marked `ROVES-LOCAL-TEMP`, never committed). Compiling needs SDK 10.0.28000.
- x86 configs fail (`Debuggers\x86\dbghelp.dll` missing); Roves ships x64 only.
- `cef_create_projects.bat` is not found when started from this agent's shell;
  run `python3 tools\gclient_hook.py` from `src\cef` instead.

## Next candidates (not done yet)

- GN args (in the CEF repository, `tools/gn_args.py`): printing/print preview,
  PDF viewer, extensions, spell check, WebRTC/media capture, background mode,
  safe browsing, Widevine/CDM, RLZ, NaCl remnants, unused codecs.
- DevTools frontend UI (keep the CDP backend).
- Remove the DEPS entries that become unused once those features are off, after
  checking `gn gen`.
