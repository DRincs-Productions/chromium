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

## Rule for what goes (user decision, 2026-12-02)

Roves is a window that only shows what the page renders. A game must be able to
do anything a web page can do in Chrome (all web platform APIs stay, even if no
game uses them today), but nothing of the browser application is kept: no
browser UI, PDF viewer, printing, bookmarks, DevTools UI, sync, extensions.

Decisions taken:

| Topic | Decision | Status (2026-12-04) |
|---|---|---|
| PDF viewer and printing (incl. `window.print()`) | remove, with the extension system that comes with them | **not done, still built**: needs CEF and Chromium code changes (`assert(enable_print_preview)` in `cef/BUILD.gn`) |
| Widevine/EME (DRM video) | remove | **not done, still built**: `assert(enable_widevine)` in `cef/BUILD.gn` |
| Languages and browser UI strings | remove; only the `en-US` fallback Chromium needs to start | **not done** |
| Chrome-style browser UI, autofill, sync, browser AI | remove (see `TODO.md` for the constraints) | **not done, still built**: no GN switch, code changes |
| WebXR devices, mDNS | off (WebXR API stays, reports no device) | **done** (change 3) |
| H.264/AAC, languages, error API | postponed, see `TODO.md` | — |

What is out of the build is checked against `ninja -t inputs libcef`; see
"Checked against the build inputs" below.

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

### 2. DEPS: drop test and CI infrastructure

Commit: `DEPS: drop test and CI infrastructure for Roves`

Removed 48 entries (all platforms): the Chrome updater and enterprise
companion test binaries (`third_party/updater/*`,
`third_party/enterprise_companion/*`), Google CI tools (`tools/luci-go`,
`tools/resultdb`, `tools/skia_goldctl/*`), conformance suites
(`third_party/webgl/src`, `third_party/webgpu-cts/src`), test/fuzz data
(`base/tracing/test/data`, `third_party/opus/tests/resources`,
`testing/libfuzzer/fuzzers/wasm_corpus`, `third_party/domato/src`,
`third_party/test_fonts/test_fonts`, `third_party/hunspell_dictionaries`,
`tools/perf/page_sets/maps_perf_test/dataset`), `third_party/webdriver/pylib`,
`third_party/js_code_coverage/node_modules`, `third_party/apache-windows-arm64`
and `docs/website`.

- **How they were chosen** (Windows x64, `Release_GN_x64`):
  1. `ninja -t inputs libcef chrome_elf cefsimple` (184448 inputs): no file
     under these entries is a build input.
  2. `gn desc //cef:libcef deps --all` and `//cef:cefsimple` (19011 targets):
     no `-I` include dir or source of those targets points into them (this
     catches header-only and `#include`d libraries that step 1 misses, e.g.
     `sqlite/src`, `fast_float`, `fp16`, which are therefore kept).
  3. `git grep` outside tests: no non-test code references them.
  Only platform-independent test/CI entries were taken. Linux/macOS build
  tools (`cpython3/linux-amd64`, `node/linux`, `typescript/linux-amd64`,
  `libc++abi`, `libunwind`, …) were kept because they cannot be checked from
  Windows.
- **Checked:** `DEPS` parses (395 deps, 61 hooks). With the 30 entries present
  on Windows moved out of the tree, `gn gen out/Release_GN_x64` still succeeds
  (34122 targets, same as before).
- **Effect:** ~1.06 GB less checkout on Windows. No effect on the binaries.
- **Not committed:** CEF's own `tarball_deps.patch` edits `DEPS` (5 lines,
  `not source_tarball`); they were kept out of this commit.

### 3. GN args: turn off browser features Roves does not use

These live in the Roves CEF fork
([DRincs-Productions/cef](https://github.com/DRincs-Productions/cef), branch
`roves/8037`, `tools/gn_args.py` → `GetRecommendedDefaultArgs()`), because CEF
generates the GN args of its builds. One CEF commit per area:

| CEF commit | Args set to `false` | Removed from libcef |
|---|---|---|
| `ad847475d` Roves: disable WebXR/VR and OpenXR on Windows | `enable_vr`, `enable_openxr` (Windows only) | `device/vr`, `chrome/browser/vr`, `content/browser/xr`, `third_party/openxr` (~140 inputs) |
| `4ce5a850e` Roves: disable the browser speech recognition service | `enable_browser_speech_service` | **reverted** in change 4e (the code needs it) |
| `a4c252ffd` Roves: disable local device discovery and media remoting | `enable_service_discovery`, `enable_mdns`, `enable_media_remoting` | mDNS client/responder, `chrome/browser/local_discovery`, `media/remoting`, Cast remoting bridge |
| `906a4ae1f` Roves: disable paint preview | `enable_paint_preview` | `chrome/browser/paint_preview`, `components/paint_preview/renderer` |
| `69cdcf123` Roves: disable Safe Browsing RAR scanning | `safe_browsing_use_unrar` | `third_party/unrar` (~51 inputs) |

- **Measured:** `ninja -t inputs libcef` goes from 184003 to 183319 inputs
  (684 fewer, 236 of them `.cc`/`.c` sources).
- **Checked:** `gn gen out/roves_check --root-target=//cef:libcef` with all of
  them succeeds (33456 targets). `--root-target` makes CEF the root of the
  graph, so Chromium's own test targets (which assert some of these features)
  are not loaded. **A full compile has not been run yet** (needs Windows SDK
  10.0.28000 locally, or a large CI runner).
- **Tried and dropped** (product code depends on them unconditionally on
  desktop, so `gn gen` fails; turning them off needs Chromium code changes):
  `enable_supervised_users` (`chrome/common`), `enable_screen_ai_service`
  (`chrome/renderer` → `services/screen_ai`), `enable_lens_desktop` /
  `enable_lens_overlay_backend` (`chrome/browser/ui/lens`),
  `build_with_model_execution` (`chrome/browser/ai`; would also drop TFLite),
  `enable_speech_service` (`chrome/services/speech`),
  `enable_on_device_translation`, `enable_compose`,
  `enable_captive_portal_detection` (`chrome/browser:core`).
- **Tried and dropped, no effect:** `enable_remoting` (Chrome Remote Desktop is
  not part of libcef).

### 4. GN args: browser account, session and internal features

CEF fork, `tools/gn_args.py`:

| CEF commit | Args set to `false` |
|---|---|
| `92b348671` Roves: disable sign-in session binding and session restore | `enable_bound_session_credentials`, `enable_session_service` |
| `b083e8a70` Roves: disable browser-only internals and test tooling | `enable_hosted_apps`, `enable_extractors`, `enable_webui_contextual_tasks_composebox`, `enable_memory_coordinator_internals`, `enable_ipc_fuzzer`, `enable_pseudolocales` |

- **Measured:** `ninja -t inputs libcef` 183319 → 182725 (594 fewer, 64
  sources). The largest parts are `chrome/browser/signin/bound_session_credentials`,
  `chrome/browser/sessions` and 16 pseudo-locale string packs.
- **Checked:** `gn gen --root-target=//cef:libcef` (33409 targets). No full
  compile yet.
- **Tried and dropped** (`gn gen` fails, so they need code changes):
  - `enable_platform_apps`: assert in `chrome/common/apps/platform_apps`;
  - `enable_webui_ntp`: `chrome/browser/ui` needs `new_tab_page:impl`;
  - `safe_browsing_mode=0`: `feedback`, `report_unsafe_site` and
    `suspicious_site_warnings` need Safe Browsing;
  - `enable_webui_certificate_viewer`: the certificate manager needs it;
  - `enable_background_contents`: needed by test targets in the CEF graph.

### 4b. GN args: no bytecode cache for WebUI scripts

CEF fork `35f816f63`: `enable_webui_generate_code_cache=false`.

- **Why:** Roves never opens `chrome://` pages. The cache is made at build time
  by `tools/code_cache_generator`, a tool built from Blink and V8, so every
  partial compile of `chrome/browser` had to build most of Chromium first.
- **Measured:** `ninja -t inputs libcef` 182725 → 182316 (409 fewer).
- **Checked:** `gn gen` of the x64 configs through `tools/gclient_hook.py`.

### 4c. GN args: no Vulkan validation layers

CEF fork `3a3a6d25e`: `dawn_enable_vulkan_validation_layers=false`,
`angle_enable_vulkan_validation_layers=false`.

- **Why:** debug tools. Dawn loads `VkLayer_khronos_validation` only with
  `--enable-dawn-backend-validation` (`dawn/native/vulkan/BackendVk.cpp`);
  ANGLE only with its debug layers, which are on with DCHECKs (non-official
  builds). A normal run never loads them: rendering is unchanged on every
  platform (user requirement).
- **Measured:** `ninja -t inputs libcef` 182316 → 181786 (530 fewer; no
  `vulkan-validation-layers` input left).
- **Checked:** `gn gen --root-target=//cef:libcef`.

### 4d. GN args: enterprise, Gemini resources, structured metrics

CEF fork `dd7f71b78`: `enterprise_proxy`, `enterprise_screenshot_protection`,
`enterprise_telomere_reporting`, `enable_glic_internal_resources`,
`structured_metrics_enabled` set to `false`. Later corrections:
`enterprise_proxy` reverted (change 4e); `enable_glic_internal_resources`
dropped, because it only applies to Chrome-branded builds and removed
nothing; `structured_metrics_enabled=false` only turns recording off, the
library (`components/metrics/structured`, 28 sources) still compiles.

- **Measured:** `ninja -t inputs libcef` 181786 → 181760 (26 fewer).
- **Checked:** `gn gen --root-target=//cef:libcef`.
- **Tried and dropped** (assert or unresolved deps in `chrome/browser`, need
  code changes): `enterprise_watermark`, `enterprise_cache_encryption`,
  `enterprise_client_certificates`, `enterprise_data_controls`,
  `enterprise_content_analysis`, `enterprise_cloud_content_analysis`,
  `enterprise_local_content_analysis`.

### 4e. Fixes found by the first sharded compile (2026-12-03)

`gn gen` accepted these args, but the code needs them; found by
`roves-verify.yml` (shards 2 and 3):

- `enterprise_proxy=false`: `chrome_content_browser_client.cc` calls
  `enterprise_net::IsEnterpriseProxyErrorHandlingEnabled` unconditionally.
  **Reverted** (CEF fork).
- `enable_browser_speech_service=false`: `chrome_browser_interface_binders.cc`
  has `#error "No speech recognition service factory on this platform."`
  (Live Caption binding). **Reverted** (CEF fork); removing it needs a code
  change.
- `enable_session_service=false`: `profile_manager.cc` uses
  `BrowserWindowInterface`, whose header arrived only through the session
  service headers. **Kept**; the header is now included directly (this fork,
  tag `154.0.8037.98-roves.3`).
- `enable_session_service=false`, `enable_bound_session_credentials=false`
  and `enable_media_remoting=false` (section 3) compile but do not link:
  the first link of libcef (sharded package build, 2026-12-08) found
  undefined symbols of `SessionService`, `SessionRestore`, `ExitTypeService`,
  `UnexportableKeyServiceFactory` and `CastRemotingConnector`, called without
  a guard from `GlobalFeatures`, `ProfileImpl`, the tab strip, startup,
  lifetime and media router code. Upstream turns them off only on Android.
  **Reverted** (CEF fork); every arg above was checked by compiling only.

### Checked against the build inputs (2026-12-04)

Every removal above was checked in `ninja -t inputs libcef` of a `gn gen
--root-target=//cef:libcef` with the fork's args (sources under each path):

| Path | Sources left | Note |
|---|---|---|
| `content/browser/xr`, `third_party/openxr` | 0 | |
| `device/vr` | 7 | only `public/mojom`: the WebXR interfaces Blink compiles; no device service |
| `chrome/browser/vr` | 1 | `vr_tab_helper.cc`, shared helper |
| `net/dns/mdns*`, `chrome/browser/local_discovery` | 0 | |
| `media/remoting` | 1 | `device_capability_checker.cc`, shared helper |
| `chrome/browser/paint_preview`, `components/paint_preview/renderer` | 0 | |
| `third_party/unrar` | 0 | |
| `chrome/browser/signin/bound_session_credentials` | 0 | |
| `chrome/browser/sessions` | 6 | tab-restore and shared utilities, not part of the session service |
| `chrome/browser/extractors` | 0 | |
| `third_party/vulkan-validation-layers` | 0 | |
| `tools/code_cache_generator` | 0 | |
| enterprise screenshot protection, telemetry reporting | 0 | |
| `components/metrics/structured` | 28 | recording off only (see 4d) |
| `chrome/services/speech` | present | reverted (4e) |
| `third_party/pdfium`, `chrome/browser/printing`, `components/printing` | 0 | change 7 |
| `chrome/browser/extensions`, `chrome/browser/glic` | 435, 193 | not done yet |

DEPS entries removed in changes 1-2 are not checked out at all; `gn gen`
would fail if the build referenced them.

### 7. PDF viewer and printing out of the build

User decision 2026-12-02 (Roves shows a game, never a document). On Windows,
basic printing needs pdfium (`printing/BUILD.gn`), so both go together:
`enable_pdf=false`, `enable_printing=false` (CEF fork `tools/gn_args.py`),
which also turns off print preview and the out-of-process print backend.

- **CEF fork:** `cef/BUILD.gn` no longer asserts `enable_print_preview`; the
  printing and PDF sources and deps (`print_util`, `print_settings_impl`, the
  Linux print dialog, print compositor, `chrome/services/printing`,
  `components/pdf`, `//pdf`, the PDF viewer resources) are built only with
  their flag. The C API is unchanged: `CefBrowserHost::Print()` does nothing,
  `PrintToPDF()` calls `OnPdfPrintFinished("", false)`,
  `CefPrintSettings::Create()` returns null (`print_settings_stub.cc`).
- **This fork:** Chrome desktop code assumed printing and the PDF viewer;
  the places that did not check the flags now do:
  - `chrome/browser/BUILD.gn` (`:core` depended on `//chrome/browser/printing`
    unconditionally), `browser_process_impl.cc`,
    `ui/browser_manager_service.cc`, `prefs/browser_prefs.cc` (includes
    guarded; their code was already guarded), `ui/browser.cc` (unused include
    removed), `ui/browser_web_contents_delegate` (print compositor call and
    dep guarded);
  - test-only deps in `chrome/test`, `chrome/browser/extensions`,
    `guest_view`, `ui/read_anything`, `ui/lens`, `contextual_tasks`,
    `renderer_context_menu`, `ui/webui/side_panel/read_anything`,
    `enterprise/data_protection`, `ui/blocked_content` (GN validates every
    target of a loaded file, even unbuilt tests). `contextual_tasks` and
    `renderer_context_menu` C++ code was already guarded by `ENABLE_PDF`.
- **Measured:** `ninja -t inputs libcef` 181760 → 177867 (3893 fewer);
  compiled sources 44175 → 42731 (1444 fewer, 3.3%). `third_party/pdfium`,
  `chrome/browser/printing`, `components/printing`, `third_party/ink`: 0.
- **Checked:** `gn gen --root-target=//cef:libcef`. Compile: sharded verify.

#### 7a. Compile fixes for PDF/printing off

Windows run 47411540572, shards 2, 3 and 4, failed to compile three files. Upstream
154.0.8037.98 assumes these paths exist on desktop. The fix only adds guards
with Chromium's own buildflags and keeps PDF dependencies conditional.

- `chrome/browser/about_flags.cc`: the `glic-pdf-summarize` entry (uses
  `features::kPdfGlicSummarize` and `kPdfGlicSummarizeVariations`, both
  declared only with `ENABLE_PDF`) is now guarded by
  `!IS_ANDROID && ENABLE_PDF`. The `align-pdf-default-print-settings-with-html`
  entry (`printing::features`, header included only with `ENABLE_PRINTING`)
  is now guarded by `ENABLE_PRINTING`. With the flags off, these two
  chrome://flags entries do not exist.
- `chrome/browser/plugins/plugin_response_interceptor_url_loader_throttle.cc`:
  the native-fallback block for `application/pdf` (`pdf::kPDFMimeType`,
  `chrome_pdf::features`) is guarded by `ENABLE_PDF`. With PDF off,
  `application/pdf` goes through the generic `GetExtensionIdForMimeType()`
  lookup like any other MIME type. Body caching for the PDF fallback now uses
  `cache_body_for_pdf_fallback`, which is `constexpr false` with PDF off. This
  copies the file's existing `is_for_oopif_pdf` `#if/#else` pattern. Responses
  that are not PDF behave as before.
- `chrome/browser/ui/views/user_education/browser_user_education_service.cc`:
  guard the PDF-only headers and promos with `ENABLE_PDF`. The Ink promos
  retain their extra `ENABLE_PDF_INK2` guard. The corresponding GN target
  declares its PDF dependencies only when PDF is enabled.
- **Checked (no build):** a small `#if` evaluator (Windows desktop flags)
  listed the PDF/printing-only symbols left in active code. With PDF and
  printing off, HEAD shows exactly the lines from the CI log
  (about_flags 11148/11149/11601, throttle 200/218/427/428). After the fix
  it shows 0. With PDF and printing on, every reference is still compiled
  (17 and 7), so nothing changes for builds with the flags on. `#if` nesting
  is balanced. A one-file compile was not possible because `out/roves_shard`
  has no generated headers. GN generation passed for "//cef:libcef". A
  static check found all 27 PDF references in the user-education source
  inside ENABLE_PDF guards. Sharded compilation is pending.

#### 7b. Follow-up fixes for PDF/printing off

Windows run 47505680252 exposed three further compile errors. Keep the
Windows sandbox switch exhaustive: Chromium 154.0.8037.98's
`sandbox/policy/mojom/sandbox.mojom` defines `kPrintBackend` based on OS,
and the existing switch branches handle it regardless of backend availability.
The context menu returns false with printing disabled. Reading Mode follows
its normal WebContents path and retains its HTTP/HTTPS action policy when PDF
support is disabled. Reuses Chromium's compile flags and existing fallback
paths without new dependencies. Sharded compilation is pending.

#### 7c. Reading Mode entry point without PDF (roves.9)

Windows run 47636295824, shard 3, failed in
`chrome/browser/ui/read_anything/read_anything_entry_point_controller.cc`:
`GetPdf()` returned `pdf::PDFDocumentHelper*` and its callers ran
`RunPdfDistillableHeuristic()`, both declared only with `ENABLE_PDF`.
`GetPdf()` and its two call sites are now inside `ENABLE_PDF`, as the heuristic
already was. `g_min_pdf_text_length_for_omnibox` stays defined in both builds
because `SetMinPdfTextLengthForTesting()` is declared unconditionally in the
header. With PDF on, the code is unchanged. With PDF off, Reading Mode goes
straight to the optimization guide and Readability checks, which is what the
old `nullptr` return did. Sharded compilation is pending.

### 8. DevTools front-end out of the build

Roves uses only the DevTools protocol (CDP: page markers, MCP bridge), never
the DevTools window. New GN arg `roves_devtools_frontend_resources`
(`content/browser/devtools/features.gni`, default true), set to false by the
CEF fork:

- `content/browser/devtools/BUILD.gn`: `grit("devtools_resources")` packs
  `roves_devtools_resources_empty.grd` instead of the grd generated by the
  third_party/devtools-frontend build. It has the same outputs and, like
  upstream's generated grd, only `COMPRESSED_PROTOCOL_JSON`: the Blink
  `protocol.json` (`protocol_file`, from
  `//third_party/blink/public/devtools_protocol:protocol_version`), brotli
  compressed, read by `devtools_resources.cc` and served as `/json/protocol`.
  `DEVTOOLS_GRD_PATH` is redefined to this grd so it keeps the generated grd's
  ids from `resource_ids.spec` (the spec is unchanged). Fix for `-roves.5`,
  where the grd was empty and `devtools_resources.cc` did not compile
  (`COMPRESSED_PROTOCOL_JSON` undeclared, Windows CI 47411540572 shard 7);
- `chrome/BUILD.gn`: `:dependencies` pulls
  `blink_devtools_frontend_resources` only when the arg is true.

The C++ (DevToolsWindow and the protocol handlers) is unchanged: Chromium's
own `enable_devtools_frontend=false` (iOS/Fuchsia) cannot be used on desktop,
33 files use `DevToolsWindow` without checking it. `CefBrowserHost::ShowDevTools`
opens a window with no content. The inspector overlay (CDP `Overlay`
highlighting) stays.

- **Measured:** `ninja -t inputs libcef` 177867 → 171192 (6675 fewer; 73
  devtools-frontend inputs left: build scripts and the protocol definition).
- **Checked:** `gn gen --root-target=//cef:libcef`. Protocol fix: `gn gen`
  (32956 targets), `blink_generate_devtools_grd` not reachable from libcef;
  the grit action run by hand with GN's arguments gives
  `COMPRESSED_PROTOCOL_JSON 51080` (the generated grd's id), a pak whose
  resource decompresses byte-identical to `protocol.json` (58 domains,
  `Overlay` included), an empty `kDevtoolsResources`; `devtools_resources.cc`
  compiles against the header. No full build.

### 9. Compose out of the build (roves.6 compile candidate)

Compose ("Help me write") is the browser's AI writing dialog for text fields:
a browser feature, not a web platform API. Upstream Chromium 154.0.8037.98
already has the switch: `enable_compose` in
`components/compose/features.gni` (default on for Windows, macOS, Linux,
ChromeOS), forwarded to the `ENABLE_COMPOSE` buildflag by
`components/compose/BUILD.gn` and exported via `chrome/common/features.gni`
(`chrome_grd_flags`). Neither file is changed; the CEF fork sets
`enable_compose=false` in `tools/gn_args.py`. No new library, no Blink,
web AI, CEF API/ABI, CDP, rendering, audio or security change.

`//chrome/browser/compose` asserts `enable_compose`, and four Chrome targets
listed it without checking (upstream never turns it off on desktop). Their
C++ already uses `BUILDFLAG(ENABLE_COMPOSE)` except one include:

- `chrome/browser/renderer_context_menu/BUILD.gn`: `:impl`, `:test_support`
  and `:browser_tests` depend on `//chrome/browser/compose` (`:test_support`)
  only `if (enable_compose)` (import `//components/compose/features.gni`);
  `render_view_context_menu.cc` and the test util were already guarded.
- `chrome/browser/ui/webui/settings/BUILD.gn`: same guard and import, plus an
  explicit `//components/compose:buildflags` dep;
  `settings_ui.cc` includes `components/compose/buildflags.h` and includes
  `compose_enabling.h` only under `BUILDFLAG(ENABLE_COMPOSE)` (its use was
  already guarded; the include was not).
- `chrome/browser/glic/BUILD.gn`: the `interactive_ui_tests` dep (test-only,
  GN loads it anyway) guarded the same way.

`components/compose/core/browser` stays: autofill links it unconditionally
(enums, metrics, mojom). The `composebox` inputs that remain are the omnibox
search box (`ui/webui/resources/cr_components/composebox`), unrelated.

- **Measured** (`ninja -t inputs libcef`, `gn gen
  --root-target=//cef:libcef`, same args as change 8 plus the new one):
  171192 → **171060** (132 fewer, none added); compiled sources 46086 →
  46074 (12: `chrome/browser/compose/*` (5), the Compose dialog views (2),
  `compose_untrusted_ui.cc`, `chrome/common/compose/type_conversions.cc`,
  the segmentation `compose_promotion.cc` model, the generated
  `compose_optimization_guide.pb.cc` and `compose_resources_map.cc`), plus
  `chrome/browser/resources/compose` (WebUI TS/HTML) and
  `compose_resources.pak`.
- **Static check:** none of the 32183 C++ sources left in the libcef inputs
  includes a header of the removed targets, or names their classes, outside
  `BUILDFLAG(ENABLE_COMPOSE)`.
- **Checked:** `gn gen` only. **Still to run:** the sharded compile
  (`roves-verify.yml`) and the full link; macOS/Linux `gn gen`.
- Logs (outside the source tree): `D:\roves-cef\compose\` (`gn-before.log`,
  `gn-after.log`, `inputs-before.txt`, `inputs-after.txt`,
  `inputs-removed.txt`, `include-check.txt`). Build dirs: `out\roves_shard`
  (before), `out\roves_compose` (after).

### 5. LASTCHANGE from a shallow checkout of the fork

Commit: `build: fall back to HEAD in lastchange.py without Change-Id commits`

- **Problem:** `build/util/lastchange.py` takes the revision and build time
  from the newest commit whose message has `Change-Id:`. A history-less
  checkout of this fork (what `automate-git.py --no-chromium-history` makes)
  holds only Roves commits, which have none. The revision became `0000…`, the
  timestamp 0, and `lld-link` failed with `invalid timestamp: -2142000` while
  linking the first Rust host build script (GitHub-hosted verify run, job
  143360257031).
- **Fix:** if the filtered search finds nothing, use the newest commit (HEAD).
  Upstream checkouts behave as before. The `DEPS` hooks are untouched because
  CEF's `tarball_deps.patch` relies on their exact lines.
- **Checked:** on a `--depth=1` clone of the fork, the original script prints
  `0000000000000000000000000000000000000000`; the fixed one prints the HEAD
  hash and its commit time.

### 6. Graphite pipeline keys: record, then precompile on a cold cache

Commit: `gpu: record and precompile Graphite pipeline keys for Roves`

The first feature the fork adds rather than removes (user decision
2026-12-02). On a launch with a cold GPU cache, the first use of a screen
compiles its Graphite pipelines and freezes a frame (100-133 ms when the
visual-novel-template settings dialog opens; a trace shows raster tasks
waiting for `TessellateStrokesRenderStep ... AnalyticClip`, i.e. stroked SVG
icons in a rounded clip with 4x MSAA, and `BitmapTextRenderStep ...
AnalyticClip`). A pipeline key holds more than its label, so drawing guessed
content in a hidden page did not reproduce it (Roves player README).

- **What:** two GPU process switches, copied from the browser command line by
  `GpuProcessHost` like the other GPU switches:
  - `--roves-record-pipeline-keys=<file>` sets
    `skgpu::graphite::ContextOptions::fPipelineCachingCallback` and appends
    the serialized key of every new pipeline to the file (each key once;
    written on a thread-pool sequence, never on the drawing threads);
  - `--roves-precompile-pipeline-keys=<file>` reads the keys and, as soon as
    the Graphite context exists, recreates them with
    `PrecompileContext::precompile()` on up to 4 `USER_VISIBLE` thread-pool
    tasks (one `PrecompileContext` each), logging
    `Roves: precompiled <n> of <total> Graphite pipelines in <ms> ms`.
- **Files:** new `gpu/command_buffer/service/roves_pipeline_keys.{h,cc}`
  (listed in `gles2_sources`); additions to `gpu_switches.{h,cc}`,
  `gpu_init.cc` (reads the files at the start of `InitializeAndStartSandbox`),
  `shared_context_state.cc` (`InitializeGraphite`) and the switch list of
  `content/browser/gpu/gpu_process_host.cc`. **Skia is not modified**: both
  hooks are public Skia API (`include/gpu/graphite/ContextOptions.h`,
  `PrecompileContext.h`). No existing Chromium or CEF API changes; without
  the switches nothing runs.
- **File format:** `RVPK`, format version 1 (uint32 LE), then
  `uint32 LE size + key bytes` per key. Keys are Skia's own serialization and
  are versioned by Skia: a key from another Skia version fails to precompile
  and is skipped, so a file must be recorded again for each CEF update. The
  recorder rewrites the file with its valid keys at start, which drops a key
  cut short by a killed process.
- **Sandbox:** the files are opened before the GPU sandbox starts. Reading
  works there on Windows and Linux. On Windows the GPU process already runs
  at low integrity, so it cannot create or write a file in the user's folders:
  recording needs `--disable-gpu-sandbox` (an existing switch; recording is a
  developer tool, never used by a shipped game). On macOS the seatbelt is
  applied at process start, so both files need a sandbox rule or an IPC path:
  not done yet.
- **Why not Chromium's own precompilation:** `graphite_precompile.cc` compiles
  a fixed list of Chrome's common pipelines (`--enable-skia-graphite-precompilation`);
  it cannot know a game's combinations of clip, MSAA and render step. The
  recorded keys are exact.
- **Checked (2026-12-09):** compiled in package build `roves.9`
  (`roves-package-chrome-7`). First run on the Roves player (CI build of
  Roves `910ad3a4369`, NVIDIA GTX 1050, 60 Hz, visual-novel-template, fresh
  cache dir, Settings opened through CDP): recording with
  `--disable-gpu-sandbox` wrote 28 keys (1956 bytes) for the menu and the
  dialog; the sandboxed GPU process read them, but logged
  `Roves: precompiled 0 of 28 Graphite pipelines in 0 ms`.
- **Fix: `SK_ENABLE_PRECOMPILE` (2026-12-09).** `PrecompileContext::precompile`
  (`third_party/skia/src/gpu/graphite/PrecompileContext.cpp`) returns false
  unless Skia is compiled with `SK_ENABLE_PRECOMPILE`. Skia's own `BUILD.gn`
  defines it (`skia_enable_precompile`, on by default); Chromium's
  `//skia/BUILD.gn` compiles the precompile sources but never defined it, as
  Chrome only uses the `PaintOptions` path of `graphite_precompile.cc`.
  `skia_library_config` (Skia's own sources only, not its dependents) now
  defines it when Skia supports the GPU. Only `PrecompileContext.cpp` reads it
  and no public header changes with it; Skia itself is still not modified.
  `PrecompileContext.cpp` compiled locally with the define. To measure next on
  a package with this change (cold first open: none vs precompile).
- **First-open measurements so far (before the fix, so precompile had no
  effect):** longest `requestAnimationFrame` interval in the 1.5 s after the
  click, fresh cache, 3 launches: 83, 83, 267 ms without keys, 117 and 83 ms
  with the keys (one launch lost its CDP target). Long animation frames
  (script) of 78-99 ms in every launch: the game's own React render of the
  dialog, which precompilation cannot remove.
- **Measured with the fix (package `roves.12`, same setup, 2026-12-09):**
  the sandboxed GPU process logs `Roves: precompiled 25 of 27 Graphite
  pipelines in ~278 ms` (keys recorded again with this build: 27). Longest
  frame of the first open, 3 cold launches: 83, 83, 100 ms without keys;
  67, 117, 83 ms with precompile. Long animation frames stay at 80-140 ms in
  both cases, so the stall is mainly the page's own main-thread work, not
  pipeline compilation.
- **Measured again without the instance tracer (package
  `roves-package-chrome-windows-24`, change 14, 2026-12-10):** 25 of 27
  pipelines in 250-349 ms. Longest frame of the first open, 3 cold launches:
  217, 117, 133 ms without keys; 100, 83, 117 ms with precompile, but with
  precompile two frames of 83-117 ms instead of one, and long animation frames
  of 107-231 ms in both cases. The total stall does not shrink. Decision: no
  product use; the switches stay in the fork for later tests.

## Candidates still under review

- Not compiled for CEF on Windows, but kept until Linux/macOS are checked:
  `third_party/openh264/src` (WebRTC H.264 encoder), `third_party/nearby/src`,
  `third_party/readability/src`, `third_party/nlohmann_json/src`,
  `third_party/spirv-cross/src`.
- Uncertain, kept: `third_party/screen-ai/*` (OCR/accessibility component),
  `third_party/breakpad`, `third_party/oak`, `third_party/chromium-bidi`,
  `third_party/llvm-libclang` (may be needed by Rust bindgen).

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

### 10. Widevine disabled and compile-only snapshot skipped

The CEF fork uses Chromium 154.0.8037.98's `enable_widevine` flag from
`third_party/widevine/cdm/widevine.gni`, guarded by upstream in
`chrome/common/media/cdm_registration.cc`. No new dependencies are needed.
The Windows GN graph loses `widevine_cdm_component_installer.obj`: 19,830
to 19,829 direct libcef link inputs. Chromium still needs the buildflags
header and its generic CDM infrastructure.

Hosted shard 1 of run 47411540572 exceeded its 5h55m timeout. The compile
check now uses Chromium's `use_v8_context_snapshot=false` from
`tools/v8_context_snapshot/v8_context_snapshot.gni`. The generated Ninja
graph confirms the snapshot producer is no longer a CEF compile dependency.
Full runtime builds keep their snapshot settings. Remote compilation is
pending.

## 11. Content-only bootstrap (in progress, user decision 2026-12-06)

Goal: libcef started on Chromium's `//content` layer instead of Chrome's
browser bootstrap, with the CEF C API and ABI unchanged (cef-rs, welding and
the Roves player stay as they are; APIs that need Chrome answer "not
supported"). Behind the CEF GN arg `roves_content_bootstrap`, off by default
until the player tests pass.

- **Measured** (`gn gen --ide=json`, Windows x64, roves.9, graph walk from
  `//cef:libcef_static`): today 16,768 targets, 4,539 of them in
  `//chrome/browser`, 45,080 C++ sources. Without the direct `//chrome` deps
  (bootstrap, resources, strings, chrome_elf, elevation service) and the
  extensions deps: 8,593 targets, 5 in `//chrome/browser` (grit headers
  pulled by `cef_make_headers`), 32,638 C++ sources (-28%, about the size of
  `headless_shell`: 32,375 objects).
- **What welding uses** (inventory 2026-12-06): OSR rendering (shared
  texture and software), input, navigation, process messages, DevTools
  protocol, cookies, auth and navigation throttles are already content-level
  in libcef. To redo without Chrome: process startup/shutdown, the browser
  context and its network context, permission prompts, the tab helpers
  (zoom, find, web-modal and JS dialogs), download delegate, context menu
  strings. Task manager, Views, Chrome style, media router, printing,
  global prefs and component updater become stubs.
- **Reference, not a base:** CEF's own Alloy bootstrap (deleted in CEF
  `a461a8972`, Chromium 128) still subclassed Chrome's `Profile` and
  `BrowserProcess` and linked `//chrome:dependencies`; it is read for the
  CEF hook points only.
- **Libraries evaluated:**
  - Adopted: `//headless:headless_browser` (+128 C++ sources, no
    `//chrome`): `HeadlessRequestContextManager` (network context, cache,
    cookies, proxy, cert verifier), `HeadlessBrowserContextOptions`,
    client hints and DevTools manager delegates, maintained upstream with
    Headless. Components: `zoom`, `find_in_page`, `javascript_dialogs`,
    `web_modal`, `embedder_support`, `prefs`.
  - Rejected: `//content/shell:content_shell_lib` (+3,072 C++ sources,
    test-oriented).
  - Rejected: Headless' permission manager (it denies everything; Roves
    needs the prompt forwarded to the player).
- **Status 2026-12-06** (CEF branch `roves/content-bootstrap`, compile check
  on `roves/verify-content`, 16 shards): `gn gen` passes with the flag on
  (33,461 targets); the graph from `//cef:libcef` has 9,001 targets and
  33,942 C++ sources (46,015 with the Chrome bootstrap); the only
  `//chrome/browser` targets left are `hang_monitor` and grit resources.
  Shared libcef code is guarded with `BUILDFLAG(ROVES_CONTENT_BOOTSTRAP)`;
  with the flag off the preprocessed code is unchanged (checked file by
  file). Components reused instead of Chrome code: content shell's
  `ShellFileSelectHelper` (file chooser), `zoom::ZoomController` and
  `find_in_page::FindTabHelper` (tab helpers), `content::MediaCaptureDevices`,
  `views::DesktopTestViewsDelegate`, `color::AddComponentsColorMixers`,
  `ContentBrowserClient::GetAcceptLangs`. Media router and task manager are
  CEF-API stubs (no provider, no task manager); DevTools windows, print
  preview, Chrome style, spell check and the component updater answer
  "not supported".
- **Permissions:** `RovesPermissionManager` (content's `PermissionControllerDelegate`) sends the types Chrome prompts for to
  `CefPermissionHandler::OnShowPermissionPrompt` with the same CEF permission
  bits as `permission_prompt.cc`, keeps the answer for the session per
  origin, and answers the other types with Chrome's defaults
  (`content_settings_registry.cc`): granted (MIDI, sanitized clipboard
  write, screen wake lock, sensors, background sync/fetch, payment handler,
  protected media; persistent storage too, so a game's saves are not
  evicted) or denied. Evaluated and rejected: `//components/permissions`
  (+366 targets, +1,469 C++ sources of prompt UI, prediction and
  auto-blocking that an embedder forwarding every prompt does not use);
  Headless' manager answers "ask" to everything. Camera, microphone and
  screen capture keep CEF's content-level `OnRequestMediaAccessPermission`.
- **Views without test code:** `RovesViewsDelegate` picks the native widget
  as `DesktopTestViewsDelegate` does (`//ui/views:test_support` is testonly
  and cannot be linked into libcef); it also covers macOS.
- **Linux toolkit:** `ui::LinuxUi` from `//ui/linux:linux_ui_factory`
  (theme, font settings, cursor theme), set up as in content shell.
- **Still open** (TODO.md): Linux/macOS compile checks, resource paks
  without `//chrome:packed_resources`, a PrefService and content settings in
  the Roves browser context, the `--remote-debugging-port` HTTP server
  (not used by the Roves MCP bridge), and the player test against the built
  CEF (`CEF_PATH`).

- **Resource packs (2026-12-29).** `//cef:roves_paks` (CEF `BUILD.gn`) writes
  `resources.pak`, `chrome_100_percent.pak`, `chrome_200_percent.pak` and
  `locales/` with only the resources of content, Blink, ui, Views and CEF:
  Headless' two lists plus the 200% images, Views, the locales and the
  DevTools overlay. The file names stay Chrome's, so `make_distrib.py`,
  cef-rs and the loader do not change. GN still parses
  `//chrome:packed_resources` and refuses two targets with one output, so
  with `roves_content_bootstrap` that target, not built, writes under `gen/`
  (`chrome/BUILD.gn`, the only Chromium change).
- **First link (2026-12-29, CEF run 52599245763).** Two undefined symbols. `headless_browser`
  used `kDefaultProfileName`, defined in `headless_shell_lib`: the definition moves to
  `headless_browser_impl.cc`, whose header declares it. CEF's `main_runner.cc` no longer calls
  Chrome's `IsNormalResultCode()` in this build (`//chrome/common:common_lib`).
- **First run (2026-12-30, `roves-package-content-windows-50`).** The Roves player v0.10.4 plays
  visual-novel-template on it: `libcef.dll` 227 MB instead of 301, one process and 34 MB less.
  A web feature page gives the same results as the Chrome bootstrap, except the system theme,
  ClearType, the language list and the pointer and keyboard locks (fixed in CEF `5aff0e3a7`) and
  Chrome's default fonts per script (open). Numbers: Roves `docs/ROVES_PERFORMANCE.md`.

## 12. Field trial testing config off in every build (2026-12-08)

The first sharded package (`cef_binary_154.0.34+roves.9`, Chrome variant)
linked and ran with `--no-sandbox`, but in the Roves player every sandboxed
subprocess died while the CEF bootstrap loaded the client DLL (`Failed to
load play.dll with error: 1114`). Loader snaps under cdb showed
`user32.dll` failing `DLL_PROCESS_ATTACH` in the Storage Service (sandbox
`kService`, win32k lockdown); with the official CEF the same `play.dll`
initializes `user32.dll` there.

Cause: CEF sets `disable_fieldtrial_testing_config=true` only when
`is_official_build` is true. Our package builds are not official (no
ThinLTO/PGO), so Chromium applied every study of
`testing/variations/fieldtrial_testing_config.json`, among them
`WinSboxNoFakeGdiInit`: without the fake GDI initialization
(`SandboxWin::AddWin32kLockdownPolicy`, `sandbox/policy/win/sandbox_win.cc`)
user32 cannot start in a win32k-locked process. Confirmed at runtime with
`--disable-field-trial-config`: sandboxed, accelerated frames
(`dx12-shared-handle`), WebGL2/WebGPU on the GPU, 60 fps, local storage kept
between launches.

Fix (CEF `tools/gn_args.py`): `disable_fieldtrial_testing_config=true` for
every Roves build, so a non-official build behaves like the published one.
A profile written by a build with the test studies can hit
`DUMP_WILL_BE_NOTREACHED` in
`components/search_engines/template_url_prepopulate_data_resolver.cc`
(keywords DB "rollback"); start such tests with a fresh cache directory.

## 13. Linux x64 and macOS arm64 packages (2026-12-09)

The sharded package build (CEF `roves/build.py`, `roves-package.yml`) now also
runs on ubuntu-24.04 and macos-26 (pushes to `roves/package-linux` and
`roves/package-macos`). Fixes the Windows build never hit:

- Linux GN args need `use_sysroot=true` (CEF's recommended args turn it off
  for local builds), with the x64 sysroot installed before `gn gen`.
- Root `BUILD.gn`: the Linux part of `gn_all` adds
  `//chrome/tools/service_discovery_sniffer`, which depends on
  `//chrome/browser/local_discovery`; with `enable_service_discovery=false`
  (change 3) that file asserts at `gn gen`. The sniffer is no longer in
  `gn_all` (a first attempt imported `chrome/common/features.gni` there, which
  broke CEF's `build.patch` context).

- macOS: `//chrome/browser/ui/cocoa` always depended on
  `//chrome/browser/printing`, which does not exist with
  `enable_printing=false` (change 7), so `gn gen` failed on
  macOS. The dependency is now conditional, and the AppleScript "print"
  command of a tab (`applescript/tab_applescript.mm`) reports that printing
  could not start when printing is not built.

- Linux: CEF links its test helpers (`libcef_test_support`, which back C API
  functions of `cef_test_helpers.h`) into libcef, and on Linux
  `//base/test:test_support` data-depends on `//third_party/test_fonts`
  (through `third_party/test_fonts/fontconfig:test_support`). The link stopped
  on the missing `Ahem.ttf`. Removing the helpers would change the CEF C API,
  so the `third_party/test_fonts/test_fonts` checkout (change 1 dropped it) is
  back for Linux only (`checkout_linux`); the fonts are build inputs and are
  not in the distribution.

## 14. Official allocator settings in Release builds (2026-12-09)

Comparison on this PC (GTX 1050, visual-novel-template, 60 s from launch,
same Roves player `play.exe` built by CI once with the official CEF 154.0.34
and once with `cef_binary_154.0.34+roves.9`, three alternated runs): the
Roves CEF used about 2.2x the CPU time (65-107 s against 30-50 s summed over
the processes), the GPU process about 3x and the renderer about 3.4x, with
about 70 MB more working set. Frame intervals were similar.

Cause found in CEF `tools/gn_args.py` (`GetConfigArgs`): for builds that are
not official, CEF turns on BackupRefPtr debugging aids. On Windows that is
`enable_backup_ref_ptr_instance_tracer=true`, a global table of every live
`raw_ptr`/`raw_ref`. On Linux it keeps PartitionAlloc-Everywhere and
BackupRefPtr, which official CEF builds turn off (CEF issues #3061, #3095).
Our package builds are Release but not official (no ThinLTO/PGO), so they got
the debugging configuration.

Fix (CEF fork, `tools/gn_args.py`): Release builds that are not ASan take
the allocator settings of an official build; Debug and ASan keep CEF's
behavior.

Measured again on 2026-12-10 with `roves-package-chrome-windows-24` (same PC,
same player, three alternated runs against the official CEF): CPU time over
60 s 41.1, 42.0 and 23.7 s for the Roves CEF (the last run started late)
against 37.8, 37.5 and 46.7 s for the official CEF, per-process split alike;
private memory 938-956 MB against 923-930 MB. Frame intervals: P95 18-21 ms
and P99 28-41 ms for the Roves CEF, P95 34-40 ms and P99 53-84 ms for the
official one, with more frames delivered (3591-3728 against 2744-3131). The
CPU regression is gone.

## 15. Zero blur animates on the compositor (2026-12-10, revised 2026-12-20)

Problem: in visual-novel-template the settings dialog's opening animation (100 ms,
tw-animate-css `enter` keyframes as used by shadcn/ui) is not seen at its first opening.
Chromium trace of that opening (Roves CEF `roves-package-chrome-windows-24`, cold cache):

- The keyframes contain `filter: blur(var(--tw-enter-blur,0))`. Blink keeps the animation on
  the main thread (`compositeFailed` 4096, `kFilterRelatedPropertyMayMovePixels`), because
  `BlurFilterOperation::MovesPixels()` is true for any blur, even `blur(0)`.
- A main-thread animation becomes ready with the timeline time of the frame after the click
  (`PendingAnimations::Update` → `NotifyReady(timeline CurrentTime)`), while the first open
  keeps the main thread busy for 200-300 ms (about 145 ms of script and 134 ms of forced style
  and layout). The animation has ended before the first frame with the dialog.
- With the same keyframes without `filter` (injected stylesheet, no build change), the
  animation ran on the compositor (cc starts it when its layer activates) for its full
  100 ms, while the main thread was still busy.

Change, as revised by the upstream review (roves.17 has patchset 4 of the CL below; the branch after it has patchset 5):

- `BlurFilterOperation::MovesPixels()` (`third_party/blink/renderer/core/style/filter_operation.cc`)
  returns false when the standard deviation is zero on both axes (a `calc()` deviation still
  counts as moving pixels), behind the stable runtime flag `ZeroBlurFilterDoesNotMovePixels`
  (kill switch). Layout and paint see the same answer, which is correct: a zero blur leaves
  every pixel where it is.
- `cc::FilterOperations::HasFilterThatMovesPixels()` returns false for a zero `BLUR`.
- `cc::FilterOperations::Blend()` interpolates lists whose functions do not match discretely,
  switching at 50% (spec and main thread), instead of jumping to the end value.
- Both cc changes sit behind the cc feature `kCcZeroBlurFilterDoesNotMovePixels`
  (`cc/base/features.h`, enabled by default; patchset 5, after review). The tag
  `154.0.8037.98-roves.17` does not have this guard yet; the behaviour with the feature
  enabled is the same, so its packages stay valid. The next tag includes it.
- roves.18 and roves.19 do not link: they named the cc feature `kZeroBlurFilterDoesNotMovePixels`,
  like the feature Blink generates from its runtime flag, and `BASE_DECLARE_FEATURE` is
  `extern "C"`, so the namespaces do not separate them (`duplicate symbol` in
  `v8_context_snapshot_generator`, CEF run 52544267096). roves.20 has the `Cc` name. Patchset 5
  of the CL below has the same clash and needs the same rename.
- Drop shadows are no longer included. The roves.15/roves.16 version also treated a zero
  `drop-shadow()` as not moving pixels and kept a local helper in `compositor_animations.cc`;
  the review rejected that because the compositor draws the shadow with the wrong colour
  (`currentColor` becomes black) and blends it in sRGB instead of Oklab.

Tests: `AnimationCompositorAnimationsTest.FilterAnimation*` (separate tests with exact failure
masks: `blur(0px)` to `none`, implicit end keyframe on `filter: none` and on `blur(5px)`,
`blur()`, `blur(0px) opacity(0.5)`, `blur(0px) blur(2px)`, `blur(0px)` to `blur(2px)`, kill
switch), `FilterOperationsTest.ZeroBlurDoesNotMovePixels` (Blink),
`FilterOperationsTest.HasFilterThatMovesPixelsZeroBlur`,
`FilterOperationsTest.ZeroBlurFilterDoesNotMovePixelsKillSwitch` and the updated
`FilterOperationsTest.BlendNonMatchingSequences` (cc). No web API changes. The roves.16 code was
verified in `roves-package-chrome-windows-30`: the original keyframes animate on the compositor
at the first open, 7-8 frames in 100 ms (see change 16).

Upstream: issue https://issues.chromium.org/issues/595842466 (2026-12-11), CL
https://chromium-review.googlesource.com/c/chromium/src/+/8962410 (patchsets 4 and 5
uploaded 2026-12-20 with the review fixes, in review). When it lands, compare it with this change and
take the landed version.

Remaining after this change (same trace, composited animation): the GPU process waits 25-45 ms
in `CommandBuffer::addRenderPass` for pipelines compiled on first use, so 4-6 frames are drawn
during the animation with one gap of 43-76 ms; with the pipeline keys recorded on this flow
precompiled (33 of 35, change 6 switches), 6-7 frames and a largest gap of 22-30 ms.

## 16. Precompile paint descriptions (2026-12-10)

Goal: compile, at GPU process start, the Graphite pipelines a game will need on its first
screens without a recording made on the same machine (change 6 needs one). Labels of the
36 pipelines recorded on the first open of the visual-novel-template settings dialog
(`--vmodule=roves_pipeline_keys=1`, change 15 flow): almost all are generic UI primitives
(`SolidColor`, `HardwareImage`, alpha-only images, `BitmapTextRenderStep[Mask]`,
`AnalyticRRectRenderStep`, `TessellateStrokes`/`TessellateWedges`, `CoverBounds`, with and
without `AnalyticClip`) in four render pass kinds (`BGRA8+D16 x1`, `RGBA8+D16 x1`,
`BGRA8+D24_S8 x4->1`, the same with MSAA load); two are the backdrop blur (`$1DBlur16`).
Chromium's own list (`graphite_precompile.cc`, `kSkiaGraphitePrecompilation`) was tuned for
other devices and did not help here (change 6).

Change (`gpu/command_buffer/service/roves_pipeline_keys.{h,cc}`, `gpu_switches`,
`content/browser/gpu/gpu_process_host.cc` copies the switch): `--roves-precompile-paints=<file>`
reads a JSON file before the sandbox starts, `{"format": 1, "cases": [...]}`, each case a
paint (`solid`, `image`, `linear_gradient`, `radial_gradient`, optional `color_filter`
`blend`/`matrix`, `image_filter` `blur`, `mask_filter` `blur`), Skia blend mode names, draw
types (`bitmap_text_mask`, `analytic_rrect`, `per_edge_aa_quad`, `non_aa_fill_rect`,
`non_simple_shape`, `drop_shadows`, ...), `clip` (also the `kAnalyticClip` variants) and render
passes (`bgra_d`, `bgra_ds_msaa`, `rgba_d`, ...). Each case goes to
`skgpu::graphite::Precompile` on background tasks, as the keys of change 6, and the log gets
`Roves: precompiled <n> of <total> paint cases in <ms> ms`. Unknown names skip the case.
Skia public API only; Skia unchanged. The descriptions are data: the player builds them
from a base set and the game's CSS effects (`roves-effects.json`), and they can be tuned
without rebuilding CEF.

Result (2026-12-10, `roves-package-chrome-windows-30` = roves.16, Roves player at
`ace51f3b4f1`, visual-novel-template without `roves-effects.json`, so only the player's base
set of 4 cases; same Windows PC, fresh Roves cache per run; trace of the first settings open
with the original keyframes):

- Change 15 confirmed: the `enter` animation with `blur(0)` now starts on the compositor
  (`WAITING_FOR_TARGET_AVAILABILITY` → `RUNNING`, no `compositeFailed`), 7-8 frames drawn during
  its 100 ms (0 before), frame gaps about 16 ms with one first gap of 24-33 ms.
- Paint cases on: `precompiled 4 of 4 paint cases in 2421 ms` (cold), 588 ms with the Skia
  cache warm; 7-8 frames, largest gap 24-32 ms. Paint cases off (switch pointing at an empty
  file): 7-8 frames, largest gap 25-33 ms. No measurable difference on this screen.
- Cost of the base set: about 5 s more CPU time in the GPU process on a cold start (10.0/9.4 s
  against 5.7/4.2 s at 9 s after launch), GPU process private memory +2 to +11 MB.
- Caveat: the GPU driver's own shader cache (outside the Roves cache) was warm after the
  earlier runs, which shortens on-demand compiles; the change 15 trace with injected keyframes
  (43-76 ms gaps) was taken earlier in the day.

## 17. macOS framework ships the resource packs again (2026-12-12)

The Roves dry run 48996649648 failed in `CefInitialize` (no en-US locale):
the macOS package built at `154.0.8037.98-roves.16` (macos-40 objects) had
`icudtl.dat`, the V8 context snapshot and `gpu_shader_cache.bin` in the
framework's `Resources`, but no `.pak` and no `<locale>.lproj`.

Cause (CEF fork, `BUILD.gn`): CEF commit 319983b23 moved
`//chrome:packed_resources` from `deps` to `data_deps` of `libcef_static`
so that CEF's objects stop waiting for the repacks (the sharded build ran out
of time). On macOS `chrome_paks("packed_resources")` sets
`copy_data_to_bundle = true` (`chrome/BUILD.gn`), so every pak and
`<locale>.lproj/locale.pak` is a `bundle_data` target (`tools/grit/repack.gni`,
`chrome/chrome_paks.gni`). GN collects `bundle_data` for a `create_bundle`
only through `deps`/`public_deps`, never through `data_deps`. Pinned
comparison: Chrome reaches them through `chrome_framework_resources`
(`public_deps`) and `chrome_dll` (`public_deps` plus `data_deps`); upstream
CEF 8037 through its `deps` entry on `libcef_static`. Windows and Linux use
`mark_as_data`, which `data_deps` carries, so only macOS lost them.

Fix (CEF only, macOS only): `cef_framework` lists `//chrome:packed_resources`
in `bundle_deps` (except in a `roves_compile_only` build). The
`mac_framework_bundle` template passes `bundle_deps` only to the
`create_bundle` step, not to the framework's shared library, so no object of
the framework or of `libcef_static` waits for the repacks. No source, API,
library or Windows/Linux change; the compiled object set is unchanged (the
paks were already in the graph through `data_deps`).

Check: CEF `roves/build.py` now fails a macOS package whose staged framework
(the cef-rs layout that is archived) lacks `icudtl.dat`, `resources.pak`,
`chrome_100_percent.pak`, `chrome_200_percent.pak` or `en.lproj/locale.pak`
(macOS names en-US `en`: `locales_as_apple_outputs` in
`build/config/locales.gni`, `ui/base/resource/resource_bundle_mac.mm`).
Checked locally only: the checker on a complete and an incomplete fake
framework (passes; fails listing the four missing files) and `py_compile`;
`gn gen` for macOS needs a Mac.

To verify on CI: a macOS package run (`roves/package-macos`), or, while the
macos-40 objects are still kept (3 days) and that run used the same CEF GN
args and Chromium tag, a relink (`roves/package-relink-macos-<run id>`): the
change touches no compile step, so those objects stay valid. Expected: the
link job passes the new framework check, the framework's `Resources` holds
the paks and one `<locale>.lproj` per locale, and the Roves dry run gets past
`CefInitialize`. Windows and Linux packages are unchanged.

CEF CI run [49001723007](https://github.com/DRincs-Productions/cef/actions/runs/49001723007) re-linked the macos-40 objects successfully and published macos-41. Its downloaded archive matched SHA256SUMS.txt and contained all four required resource packs, including the English locale. The Roves three-platform dry run checks player startup with this package.

## 18. Even external begin frames (2026-12-23, CEF only)

CEF 154's `SendExternalBeginFrame` stamps each frame with the time the request
reaches the UI thread and always reports a 60 Hz interval. With the Roves
player pacing the page from its swap chain, `requestAnimationFrame` timestamps
ranged over 13.4-21.7 ms at 60 Hz (p1-p99).

Fix (CEF commit `4a077fd4e`, `render_widget_host_view_osr.{h,cc}`): the
interval comes from `windowless_frame_rate`; the frame time keeps the display's
cadence and follows lateness slowly; the capturer's minimum period is half an
interval, so jitter drops no frame. `--roves-begin-frame-deadline=<0..100>`
(default 0, upstream behaviour) lets Viz wait for the page's new frame.

Package `roves-package-chrome-windows-45` re-linked the objects of run
50653110832 with the seven OSR objects compiled again (run 51359972873).
Measured on a GTX 1050 at 60 Hz: 16.2-16.9 ms. The deadline at 66% lost as many
frames as at 0, so it stays off. macOS and Linux players do not use external
begin frames.

## 19. GPU choice with the GPU code in the main process (2026-12-29)

With `--in-process-gpu` (the Roves player with Steam, whose overlay draws in the swap chains of
the game's process) `GpuInit::InitializeInProcess()` computes the driver workarounds but never
calls `SetupGLDisplayManagerEGL()`, which only `InitializeAndStartSandbox()` does. ANGLE, and
Graphite's Dawn device that follows ANGLE's adapter, then stay on the adapter Windows lists
first, on laptops often the integrated one, and `force_high_performance_gpu` has no effect.

Change (`gpu/ipc/service/gpu_init.cc`, Windows only): the same call, at the same point of the
sequence. With one GPU it selects that GPU, as in the GPU process. The player passes
`force_high_performance_gpu`, the workaround's own name: Chromium copies it to the GPU process
and reads it in process too (`--force-high-performance-gpu` is only translated for the GPU
process).

Not verified on a computer with two GPUs yet.

## 20. Pipeline keys recorded inside the sandbox (2027-01-02)

Change 6 needed `--disable-gpu-sandbox` to record, so only developers could use it. Now the
browser allows the file of `--roves-record-pipeline-keys` in the GPU process's sandbox policy
(Windows; that one absolute path, nothing else), and `GpuInit::InitializeInProcess()` opens the
files too, for `--in-process-gpu`. The two switches may name the same file: its keys
are taken out of it when they start to compile, and each is written back after it compiled. Keys of another Skia version disappear by themselves,
and a key that crashed the process is not read again.

Why: with the shader caches on disk the player still lost about 100 ms at the first open of a
blurred dialog. The page was idle (long animation frames: 0 ms of blocking time); the frame waited
for pipelines. Packaged visual novel, GTX 1050, 4 alternated launches with the keys of one earlier
launch (2 KB): opening 33 ms in every launch and nothing at closing, against 33-100 ms and 50 ms
without.

With the automatic recording (roves.22, 7 alternated launches after the first): opening 100 -> 33 ms,
closing 50 -> 17 ms (medians), but the first contentful paint went from 448 to 532 ms, over 700 ms in
3 launches of 7: the keys were compiled on 4 threads beside the first screen. Since roves.23 they wait
2 seconds and use one thread.

Files: `gpu/command_buffer/service/roves_pipeline_keys.{h,cc}`, `gpu/ipc/service/gpu_init.cc`,
`content/browser/gpu/gpu_process_host.cc`.

## Next candidates (not done yet)

- GN args (in the CEF repository, `tools/gn_args.py`): printing/print preview,
  PDF viewer, extensions, spell check, WebRTC/media capture, background mode,
  safe browsing, Widevine/CDM, RLZ, NaCl remnants, unused codecs.
- DevTools frontend UI (keep the CDP backend).
- Remove the DEPS entries that become unused once those features are off, after
  checking `gn gen`.
