# re:moonlight

A TV-friendly fork of [Moonlight Qt](https://github.com/moonlight-stream/moonlight-qt), built for a Raspberry Pi 5, a couch and a pile of controllers.

I wanted to pick a game, swap player order and reconnect a controller without getting up to find a keyboard. So I made this fork with a lot of help from AI. **Expect some AI slop.** This is a personal project, and the living room is the test lab.

**Linux ARM64** · [Trixie](https://github.com/ReLoia/moonlight-qt/releases/latest/download/moonlight-linux-arm64-trixie.deb) · [Bookworm](https://github.com/ReLoia/moonlight-qt/releases/latest/download/moonlight-linux-arm64-bookworm.deb) · [Release notes](https://github.com/ReLoia/moonlight-qt/releases/latest)

| Pick a PC | Pick a game |
| :---: | :---: |
| [![Home screen with Studio selected and two controllers connected](docs/screenshots/home.png)](docs/screenshots/home.png) | [![Launcher carousel with Playnite selected and its play time below](docs/screenshots/library.png)](docs/screenshots/library.png) |

*Captured in re:moonlight 2026.12 with sample PCs, controllers, cover art and play times. Click either screenshot to enlarge it.*

## From the couch

- **Home and library.** Scroll through PCs and games with the D-pad. Each launcher shows how long you’ve streamed it on that PC.
- **Player order.** The bottom-left row shows connected controllers in player order, with distinct PlayStation and Xbox icons. Press **A** to pick up a controller, move it with the D-pad and press **A** again to drop it. Press **Down** outside move mode to open its menu.
- **Bluetooth.** Reconnect a pad or enter its address with the on-screen keypad. On Linux this uses `bluetoothctl` from BlueZ.
- **Navigation.** Press **Left** on the first controller to jump back to the last game. In settings, **Left / Right** switches columns. Press **A** to edit the bitrate and **A / B** to finish.
- **TV remotes.** HDMI-CEC works when the OS maps the remote to keyboard input. A remote button mapped to **F15** opens the selected controller’s menu.

## During a stream

<img align="right" width="270" src="docs/screenshots/mouse-mode.png" alt="Mouse mode shortcut menu with Show debug stats selected">

With gamepad mouse control enabled, hold **Start / Options** to enter or leave mouse mode.

| Button in mouse mode | Action |
| --- | --- |
| Guide / PS | Open the shortcut menu |
| LB / L1 or RB / R1 | Switch host windows |
| D-pad, then A / Cross | Select and run a shortcut |
| B / Circle | Close the menu |

The menu lets you toggle stream stats, send **Ctrl+Alt+Delete** or **Win+R**, or return to re:moonlight. If two people use mouse mode, each gets a numbered marker on the TV. Both share the host’s mouse pointer.

<br clear="right">

## Install on Raspberry Pi OS (64-bit)

Set up [Sunshine](https://github.com/LizardByte/Sunshine) on your gaming PC. Check the OS on the Pi with `grep VERSION_CODENAME /etc/os-release`. Download the matching package and open a terminal in the download folder.

| OS | ARM64 download | Install |
| --- | --- | --- |
| Debian 13 / Raspberry Pi OS Trixie | [moonlight-linux-arm64-trixie.deb](https://github.com/ReLoia/moonlight-qt/releases/latest/download/moonlight-linux-arm64-trixie.deb) | `sudo apt install ./moonlight-linux-arm64-trixie.deb` |
| Debian 12 / Raspberry Pi OS Bookworm | [moonlight-linux-arm64-bookworm.deb](https://github.com/ReLoia/moonlight-qt/releases/latest/download/moonlight-linux-arm64-bookworm.deb) | `sudo apt install ./moonlight-linux-arm64-bookworm.deb` |

Launch **re:moonlight** from the desktop menu or run `moonlight`.

Select your PC and enter the pairing PIN in Sunshine. Pick a game or launcher to start streaming.

Upgrading from an earlier build? The package is still `moonlight-qt`, the command is still `moonlight`, and the app uses the same profile for settings and pairings.

## Build from source on Linux

Install the Qt 6 and native development packages listed in the [ARM64 build workflow](.github/workflows/release-arm64.yml), then run the following commands.

```sh
git clone --recurse-submodules https://github.com/ReLoia/moonlight-qt.git
cd moonlight-qt
mkdir build && cd build
qmake6 ../moonlight-qt.pro CONFIG+=release
make -j"$(nproc)" release
./app/moonlight
```

After pulling changes, run `git submodule update --init --recursive` from the repository root before rebuilding.

[GPLv3 license](LICENSE) · [Upstream Moonlight Qt](https://github.com/moonlight-stream/moonlight-qt)
