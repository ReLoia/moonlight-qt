# AGENTS.md — notes for AI assistants

re:moonlight is a fork of moonlight-qt with extra local features
(gamepad player-order sidebar, Bluetooth device dialog, TV-remote friendly
navigation). Notes below are conventions **future AI edits must follow**.

## Version stamp (required on every edit)

The home screen (`app/gui/PcView.qml`) and `moonlight --version` share
`ClientVersion::Version` in `app/clientversion.h`. Update this constant
for the fork. Keep `app/version.txt` for the upstream Moonlight Qt version.

Format is `2026.N`, where `N` is the edit counter. A user-requested patch
can add a suffix, as in `2026.12.1`. Drop the suffix when incrementing `N`.

- **Bump `N` by 1 every time you make a change to this app** (any file under
  `app/`), and update the history table below in the same edit.
- One bump per edit session/batch, not per file touched.
- Never reset `N` or change the year prefix unless the user asks for it.

| Version | Change |
|---------|--------|
| 2026.1  | Bluetooth dialog lists *all* devices (`bluetoothctl devices`, not only paired), Connect/Disconnect by MAC entry, `connectByName()`, "Connect" action for not-connected controllers in the controller sidebar |
| 2026.2  | F15 opens the controller context menu (TV remotes), version stamp added, device count in the Bluetooth dialog header, last-known list kept when a Bluetooth read fails, AGENTS.md created |
| 2026.3  | Down arrow (KEY_DOWN / CEC remote) opens the controller context menu instead of leaving the sidebar |
| 2026.4  | Every Bluetooth connect is preceded by a disconnect (controllers that need the link dropped first); dialog content anchored to the popup width so rows and Connect buttons no longer overflow |
| 2026.5  | Controller-name mouse mode overlay and Guide-button shortcut drawer, bumper window switching, controller and TV remote navigation with MAC keypad in Bluetooth devices, and a fix and diagnostics for gamepad slot routing |
| 2026.6  | Independent, numbered cursor markers on the client when two or more controllers are in mouse mode, and a fix and diagnostic for shared device identities overwriting the remembered player slot |
| 2026.7  | Early startup screen, PlayStation icons and carousel return, directional settings navigation, compact mouse overlays and debug toggle |
| 2026.8  | Remove the upstream version and Discord invite from settings |
| 2026.9  | Keep the focus ring aligned when the bitrate reset button appears |
| 2026.10  | Preview launcher play time, launch animation and a reactive home and library |
| 2026.11  | Integrate upstream 292c58a5 with fork navigation, player assignment, mouse input and overlays on the integration branch. Restore valid upstream version metadata for Qt |
| 2026.12  | Restore the plain Material background on the home screen, in the launcher library and during stream launch. Use neutral grays for PC icons and settings. Rename the client to re:moonlight while preserving existing profiles |
| 2026.12.1 | Share the fork version between the home screen and CLI, show the upstream version alongside it, and handle Linux version queries without opening a display |
| 2026.12.2 | Fix Steam Link and macOS compilation, add the AppImage icon and standardize build artifact names |

## Build / environment

- `app/app.pro` (qmake, C++17). Defines `QT_DISABLE_DEPRECATED_BEFORE=0x060000`,
  so deprecated overloads such as the 1-argument `QProcess::finished(int)`
  are unavailable — always use the 2-argument form.
- QML files are compiled into resources; **QML and C++ changes both need a
  rebuild** before they show up in the running app. A "nothing changed"
  report from the user is often just a stale binary.
- `qtdeclarative5-dev` (QtQml/QtQuick dev) is *not* installed in this
  workspace, so QML cannot be parsed or loaded here — check QML by careful
  review (balanced braces/quotes) before handing it over.

## UI conventions in this fork

- **Never disable a focused button** (keyboard/gamepad focus would be lost
  and the UI stops responding). Guard `onClicked` with the busy state
  instead; `BluetoothDialog.qml` follows this rule throughout.
- Focus repairs matter: rebuilding a list destroys the delegate holding
  focus. Defer list rebuilds with `Qt.callLater()` after a menu action
  (see `setEntryDisconnected()` in `app/gui/ControllerPanel.qml`).
- The Bluetooth backend (`app/backend/bluetoothcontrollers.cpp`) shells out
  to `bluetoothctl`; every command goes through `runTool()`, which guarantees
  exactly one handler call via a timeout — keep that property when adding
  commands.
