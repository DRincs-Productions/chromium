# Proposal: jobs that move from Chromium to the Roves player

Status: proposal, 2026-12-02. Nothing here is implemented yet.

Rule (`cef/AGENTS.md`, "Delegate to the Roves player"): a job may move from
Chromium to the player only when graphics and audio performance are not
affected, and the web API the game sees stays the same. Afterwards the Chromium
code that did the job can be switched off or removed (recorded in
`ROVES_CHANGES.md`).

What the player has today (`support/vendor/wgpu-weld/welding`,
`support/cef-*-player|gate` in the Roves repository):

- windowless (off-screen) CEF, one browser, frames composed with wgpu, input
  from SDL3;
- handlers: load start/end/error, render process terminated, popups (denied),
  permissions and media access (denied unless the host answers), downloads
  (denied), context menu (suppressed), console, cursor, IME, DevTools protocol;
- no `CefDialogHandler`, `CefJSDialogHandler` or `CefAccessibilityHandler`;
- a document-start script injected through CDP (`page_init.rs`, markers
  `window.__ROVES__`), and the host API `/__roves/<module>/<cmd>` used by
  `@drincs/roves-api`.

## Summary

| # | Job | Player side | Chromium/CEF change | Priority |
|---|---|---|---|---|
| 1 | Error pages, renderer crash | own screen from existing handlers | none | 1 |
| 2 | `alert`/`confirm`/`prompt`, `beforeunload` | `CefJSDialogHandler` + overlay drawn by the player | none | 1 |
| 3 | File pickers | `CefDialogHandler` + SDL3 file dialogs | none | 1 |
| 4 | Notifications | page shim + in-game notification from `roves-api` | none to deliver them | 2 |
| 5 | Accessibility | `CefAccessibilityHandler` → AccessKit | none | 2 |
| 6 | Single document: no tabs, windows or navigations | runtime switches | switches, then removals | 2 |
| 7 | Gamepad | SDL3 | yes, a hook in `device/gamepad` | 3 |
| 8 | Screen sharing (`getDisplayMedia`) | player picks the source | to check | 4 |
| 9 | Clipboard | SDL3 | yes, a hook | consoles only |

Priority 1 needs no engine change and also removes translated strings (see
`TODO.md`, "Languages").

## 1. Error pages and renderer crash

- **Today:** `on_load_error` and `on_render_process_terminated` already exist in
  welding and only log and raise a navigation event. Chromium still draws its
  own error page in the game window, in Chromium's language and style.
- **Proposal:** the player turns both into the "engine messages" API of
  `TODO.md`. On a main-frame load error or a crash it shows its own screen
  (localised by Roves) with "retry" and "quit". For an error the game can
  handle, it also tells the game (see "Messages to the game" below).
- **Chromium afterwards:** the net error page (`components/error_page`, the
  `neterror` resources and strings) is no longer shown and can be removed after a
  check that CEF does not require it.
- **Performance:** none (only on failure).

## 2. JavaScript dialogs

- **Today:** no `CefJSDialogHandler`; CEF's default dialog is used.
- **Constraint:** `alert`, `confirm` and `prompt` are synchronous. While one is
  open the game's JavaScript is blocked, so the game cannot draw the dialog in
  its own DOM. The player has to draw it.
- **Proposal:** `CefJSDialogHandler::OnJSDialog` and `OnBeforeUnloadDialog`
  return true and keep the callback. The player draws a small modal overlay with
  wgpu on top of the last game frame. The page is blocked, so it is not
  rendering frames and there is no cost to the game. `prompt` needs a text
  field, with SDL3 text input and IME as for the game. `beforeunload` only
  matters when the window closes: reload and navigation are already blocked.
- **Simpler first step:** `SDL_ShowMessageBox` for `alert` and `confirm` on
  desktop. It has no text field and is not drawn on consoles, so the overlay is
  the final form.
- **Chromium afterwards:** the dialog UI is no longer used. Its strings go with
  "Languages".

## 3. File pickers

- **Today:** CEF's default, the native dialog of the platform
  (`ui/shell_dialogs`).
- **Proposal:** `CefDialogHandler::OnFileDialog` returns true and opens SDL3's
  asynchronous dialogs (`SDL_ShowOpenFileDialog`, `SDL_ShowSaveFileDialog`,
  `SDL_ShowOpenFolderDialog`), parented to the game window, with the filters CEF
  passes. The result goes back through the `CefFileDialogCallback`. This covers
  `<input type=file>` and the File System Access pickers. The SDL3 dialogs work
  on Windows, macOS and Linux (portal/zenity), and the same handler is where a
  console port plugs in its own picker.
- **Chromium afterwards:** the per-platform `ui/shell_dialogs` code is no
  longer reached; removal to check (content still references the interface).
- **Performance:** none.

## 4. Notifications (user decision 2026-12-02)

Notifications are not shown by the operating system or Steam. They are passed to
Roves, which shows them in the game. Steam or the OS can come later as extra
backends (`TODO.md`).

- **Today:** the permission is denied; CEF has no notification handler.
- **Proposal:**
  - The document-start script (`page_init.rs`) installs a `Notification` that
    has the same API as the web one. It reports `permission === "granted"`,
    `requestPermission()` resolves to `"granted"`, and the constructor fires
    `show`, `click` and `close`. The script also overrides
    `ServiceWorkerRegistration.prototype.showNotification` /
    `getNotifications` when called from the page.
  - The notification goes to `@drincs/roves-api` (a new `notifications`
    module). By default it draws an in-game notification as a DOM overlay. The
    game can replace the drawing with its own handler, so the notification
    matches its style.
  - Every notification is also sent to the player through the host API
    (`/__roves/notifications/show`). The player does nothing with it today. It
    is the point where Steam or OS notifications plug in later, and where a
    notification can be kept while the window is minimised.
- **Limit:** `self.registration.showNotification` called inside a service
  worker is not covered, because the shim only runs in documents. Decide
  whether this needs a Chromium hook or stays unsupported (documented).
- **Chromium afterwards:** with the permission denied and the API replaced,
  Chromium's notification service and platform bridges are never reached.
  Removal to check.
- **Performance:** a DOM overlay drawn only while visible. The game chooses
  its look.
- **Documentation:** roves-api docs, wiki and the `roves` skill (new module).

## 5. Accessibility

- **Today:** in windowless rendering Chromium has no native window, so its
  platform accessibility (UIA, NSAccessibility, AT-SPI) does not reach screen
  readers. To verify with a screen reader on the current player.
- **Proposal:** `CefRenderHandler::GetAccessibilityHandler` returns a handler.
  `OnAccessibilityTreeChange` and `OnAccessibilityLocationChange` feed AccessKit
  (maintained Rust crate with Windows, macOS and Unix adapters), attached to
  the SDL3 window. Turn on `SetAccessibilityState(STATE_ENABLED)` only when
  AccessKit reports an assistive technology. Building the tree costs renderer
  CPU, so it must stay off otherwise.
- **Chromium afterwards:** the platform bridges in `ui/accessibility/platform`
  are possibly removable (to check).
- **Performance:** zero without a screen reader; measure with one.

## 6. Single document: no tabs, windows or navigations

Roves runs one document per window. Popups, new windows and full navigations
are blocked. Chromium keeps machinery for many tabs and navigations that, in
Roves, only costs memory or CPU.

| Feature | Why it is useless in Roves | Proposal |
|---|---|---|
| Spare renderer (`kSpareRendererForSitePerProcess`) | a renderer kept warm for the next navigation, which never comes; wastes a process and its RAM | disable at launch (`--disable-features`), measure RAM |
| Back/forward cache (`kBackForwardCache`) | keeps old pages alive across navigations, which are blocked | `--disable-back-forward-cache` |
| Prerender/prefetch (Speculation Rules, `kPrerender2`) | prerenders a navigation that will be blocked: a second renderer, wasted CPU/GPU | disable |
| Tab lifecycle: discarding, freezing, memory saver (`chrome/browser/resource_coordinator`), tab strip and session restore | one page and no tabs | check what libcef still compiles; GN arg or code removal |
| Chrome-style browser windows in CEF (toolbar, tabs, `libcef/browser/chrome/views`) | Roves uses Alloy-style windowless rendering only | large CEF change: remove Chrome style; evaluate size first |
| Document Picture-in-Picture, video Picture-in-Picture | open a second window | keep disabled (`DocumentPictureInPictureAPI`); decide whether video PiP is offered |

Stays: Web APIs that also work with one document (BroadcastChannel,
SharedWorker, Service Worker, Web Locks, History API, iframes). The page-hidden
throttling when the window is minimised stays, because it saves battery.

Runtime switches are a player change (`app.rs`, where `enable-features` is
already set) and can be tried first. Code removals follow once measured.

## 7. Gamepad

- **Today:** Chromium reads gamepads with its own per-platform backends
  (XInput, Windows.Gaming.Input, RawInput, GameController/IOKit, evdev).
- **Why:** SDL3 knows more controllers and mappings, already handles the
  player's input, and has console ports.
- **Chromium change needed:** CEF has no gamepad API. Options:
  - A: a `GamepadDataFetcher` in Chromium that uses SDL3 itself, inside the
    device service. No CEF API change, but libcef then links SDL3.
  - B: an extra exported function in libcef that the player calls with its SDL3
    state. The cef-rs bindings are unchanged because the player loads the
    symbol itself.
  - Decide after a prototype.
- **Performance:** Chromium already polls and shares the state through shared
  memory, and the player must hand over the latest state without adding a
  frame. Measure input latency against Chrome. Rumble (`vibrationActuator`)
  maps to `SDL_RumbleGamepad`.

## 8. Screen sharing (`getDisplayMedia`)

Denied today (Alloy style denies by default). If a game needs it, the player
grants `CEF_MEDIA_PERMISSION_DESKTOP_VIDEO_CAPTURE` and picks the source.
To check: how CEF chooses the source in windowless mode, and whether choosing
"the game window" needs a small CEF change. Low priority: no game asks for it.

## 9. Clipboard

Chromium's per-platform `ui/base/clipboard` works on desktop. Delegating to
SDL3 matters only for console ports. Keep in `TODO.md`.

## Messages to the game

Items 1, 2 and 4 need the player to tell the page something. Today the host API
is request/response (the page calls `/__roves/`). Options:

- the player runs a small script in the page through the existing in-process
  DevTools channel (`Runtime.evaluate`), which dispatches a DOM event read by
  `roves-api`;
- or `roves-api` keeps one long-poll or WebSocket to the loopback server.

The first reuses what `page_init.rs` already does.

## Order

1. Items 1, 2, 3 and the runtime switches of item 6: player-only, measurable,
   no engine rebuild.
2. Item 4 (notifications) with the new `roves-api` module and docs.
3. Item 5 after a screen-reader check of the current player.
4. Then the Chromium removals they allow, one commit each.
5. Item 7 after a prototype; items 8 and 9 on demand.
