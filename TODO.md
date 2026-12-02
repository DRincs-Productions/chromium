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
