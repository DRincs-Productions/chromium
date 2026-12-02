# Roves TODO

Evaluations postponed while stripping Chromium/CEF for Roves. Each item says
the current state, why it is open, and what to check. Decisions and finished
work go in `ROVES_CHANGES.md`.

Guiding rule (user decision, 2026-12-02): a game must be able to do anything a
web page can do in Chrome; only the browser application (UI, PDF, bookmarks,
DevTools UI, sync, …) is removed.

## Proprietary codecs (H.264/AAC)

- **Now:** not enabled; the build uses CEF's defaults.
- **Why open:** Pixi'VN's own video example is `.mp4` with H.264 + AAC. Games
  that ship MP4 video may not play it.
- **To check:**
  1. Does the official CEF 154 build Roves uses today play H.264/AAC?
  2. What would turning it on (`proprietary_codecs=true`,
     `ffmpeg_branding="Chrome"`) mean for licensing and patents?
  3. How much bigger does `libcef` get?
  4. Alternative: document WebM (VP9/AV1 + Opus) for games.

## WebXR / OpenXR

- **Now:** off (`enable_vr=false`, `enable_openxr=false`; CEF fork commit
  `ad847475d`).
- **Why open:** WebXR is a web API; an HTML5 VR game would need it.
- **To check:** demand from games, and the size of the code it adds back
  (~140 libcef build inputs: `device/vr`, `chrome/browser/vr`,
  `content/browser/xr`, `third_party/openxr`).

## mDNS

- **Now:** off (`enable_mdns=false`; CEF fork commit `a4c252ffd`, together
  with service discovery and media remoting).
- **What it does:** WebRTC publishes random `<uuid>.local` names instead of the
  machine's local IP addresses in ICE candidates and resolves them through
  mDNS. This keeps local IPs private and lets two players on the same network
  connect directly.
- **To check:** whether multiplayer WebRTC games on the same LAN still connect
  without it, and what is exposed instead (local IPs or no host candidates).
  Code involved: `net/dns/mdns_*`, `services/network/mdns_responder.cc`.
- **Roves instead?** Only in part. The `.local` names live inside WebRTC and the
  network service; CEF has no handler for them, so the player cannot take
  that over without a Chromium hook. What the player can offer is LAN
  discovery for games (find other players on the network) through the host
  API, with a maintained Rust crate (e.g. `mdns-sd`); games then connect with
  WebRTC or WebSocket. See "Delegate to the Roves player".

## Languages

- **Now (planned):** only `locales/en-US.pak` as Chromium's fallback, with the
  browser UI strings removed.
- **Why open:** with no browser UI, translations are only visible in strings
  Chromium draws inside the page:
  - form validation messages;
  - `alert`/`confirm`/`prompt` buttons;
  - media control labels;
  - network error pages.
- **To check:** whether to bring back all languages or a few main ones.

## Roves API for engine messages and errors

- **Idea:** instead of relying on Chromium's translated strings, give the game
  and the player an API that receives these messages and shows or translates
  them itself:
  - validation errors;
  - JS dialogs;
  - load and network errors;
  - renderer crashes.
- **To check:** which CEF handlers can deliver them (`CefJSDialogHandler`,
  `CefLoadHandler::OnLoadError`, `CefRequestHandler::OnRenderProcessTerminated`,
  console messages). Also how the Roves host API (`/__roves/`) and `roves-api`
  would expose them to the game.

## Precompile the game's Graphite pipelines from recorded keys

- **Now:** recording and precompilation are in the GPU process
  (`ROVES_CHANGES.md`, change 6: `--roves-record-pipeline-keys`,
  `--roves-precompile-pipeline-keys`), not yet compiled or measured.
- **Next:**
  1. Compile it with `roves-verify.yml`, then build a full libcef.
  2. Roves player: pass `--roves-precompile-pipeline-keys=<game>/roves-pipelines.bin`
     when the package has one; a record mode that adds
     `--roves-record-pipeline-keys` and `--disable-gpu-sandbox`, used by the
     developer or by the CI MCP playtest while it walks the game's screens.
  3. roves-cli: put the recorded file in the package (`game/roves-pipelines.bin`)
     with the CEF version it belongs to; drop it when the version differs.
  4. A baseline set shipped with the player, recorded by us for each CEF
     version on the template and typical shadcn/Tailwind screens, so a game
     without its own keys still gets the common UI pipelines.
  5. Measure against `prepare()` on the same scene (first open, P95/P99,
     startup time); keep `prepare()` for the game's own JS warmup.
  6. macOS: the GPU seatbelt is applied at process start, so reading the file
     needs a sandbox rule or an IPC path from the browser.
- **Also to measure (no fork needed):** Chromium's existing
  `SkiaGraphiteSmallPathAtlas` feature with `min_path_size_for_msaa` draws
  paths smaller than that size through a path atlas instead of tessellation
  with MSAA, which would remove the slowest pipeline family seen in the trace
  (stroked icons, 45-73 ms) for every game. The cost is CPU rasterization of
  small paths. Try it on the player with
  `--enable-features=SkiaGraphiteSmallPathAtlas:min_path_size_for_msaa/<px>`.

## Delegate to the Roves player

Roves runs one game document per window. The document can have many routes
(History API, `#` fragments); those are same-document navigations and stay
fully supported. "No navigation" below means only full navigations that would
replace the document, which the player already blocks.

Rule (user decision 2026-12-02, see `cef/AGENTS.md`): work can move from
Chromium to the Roves player when graphics and audio performance are not
affected; the web API the game sees stays the same. Candidates, best first:

| Job | Today | Roves would use | Chromium change needed | What Chromium could drop |
|---|---|---|---|---|
| File pickers (`<input type=file>`, `showOpenFilePicker`/`showSaveFilePicker`) | Chromium's native dialogs | `CefDialogHandler::OnFileDialog` + SDL3 file dialogs | none (handler) | per-platform `ui/shell_dialogs` code |
| `alert`/`confirm`/`prompt`, `beforeunload` | Chromium dialog UI | `CefJSDialogHandler`, drawn by the player or `SDL_ShowMessageBox` | none (handler) | dialog UI and its strings (see "Languages") |
| Load/network errors, renderer crash | Chromium error pages | `CefLoadHandler::OnLoadError`, `OnRenderProcessTerminated` | none (handler) | net error page resources and strings |
| Accessibility | in windowless rendering Chromium has no native window, so screen readers get nothing | `CefAccessibilityHandler` tree → AccessKit (maintained Rust crate) | none (handler); later maybe the platform bridges | possibly `ui/accessibility/platform/*` bridges (to check) |
| Screen sharing picker (`getDisplayMedia`) | denied | `CefPermissionHandler` media access: the player picks the source (e.g. the game window) | none (handler) | picker UI, if it is compiled in |
| Gamepad | Chromium's own backends (XInput, Windows.Gaming.Input, RawInput, GameController/IOKit, evdev) | SDL3 gamepads (more controllers and mappings, console ports) | yes: a data fetcher fed by the embedder in `device/gamepad`; CEF has no API | per-platform gamepad backends |
| Clipboard | Chromium's per-platform `ui/base/clipboard` | SDL3 clipboard | yes: hook; low priority | per-platform clipboard code (consoles only) |
| Notifications | denied | passed to Roves and shown inside the game (user decision 2026-12-02); later also Steam or OS notifications when available | none: page shim + `roves-api` (CEF has no notification handler) | notification service and platform bridges |
| LAN discovery (see "mDNS") | off | host API + Rust mDNS crate | none for discovery | — |
| Spare renderer (`kSpareRendererForSitePerProcess`) | a process kept warm for a full navigation that never comes | `--disable-features` in the player (`app.rs`), measure RAM | none | — |
| Back/forward cache (`kBackForwardCache`) | keeps old documents across full navigations (routes do not use it) | `--disable-back-forward-cache` | none | possibly the bfcache code |
| Prerender/prefetch (Speculation Rules, `kPrerender2`) | would prerender a new document that the player blocks: a second renderer, wasted CPU/GPU | disable the feature | none | possibly prerender code |
| Picture-in-Picture (document and video) | opens a second window | keep `DocumentPictureInPictureAPI` off; decide on video PiP | none | — |
| Tab lifecycle (discarding, freezing, memory saver), tab strip, session restore, Chrome-style CEF windows | one page, no tabs, Alloy-style windowless only | — | GN args or code removal (Chrome style: large CEF change, size it first) | `chrome/browser/resource_coordinator`, `libcef/browser/chrome/views`, … |

Stay in Chromium (performance or correctness): GPU process, compositor,
Skia/Graphite, Dawn, ANGLE, video decode, audio output, V8/Blink, input event
dispatch (the player already feeds SDL3 events through CEF), page networking,
storage, fonts.

For each item: check the CEF handler or design the minimal hook, implement the
player side, measure (input latency and frame times when input is involved),
then switch off or remove the Chromium code and record it in
`ROVES_CHANGES.md`.

## Notifications through Steam or the OS

- **Now (planned):** notifications are passed to Roves and drawn inside the
  game (`ROVES_DELEGATION.md`, item 4).
- **Later:** when the game runs on Steam, or the OS offers notifications, the
  player may also show them there (Steam overlay, Windows toasts, macOS
  `UNUserNotificationCenter`, Linux `org.freedesktop.Notifications`), e.g. while
  the window is minimised. Check maintained Rust crates (`notify-rust`,
  steamworks-rs) and let the game choose.
