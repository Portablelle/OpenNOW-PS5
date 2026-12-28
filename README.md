<p align="center">
  <img src="docs/branding/opennow-icon-beta.png" width="128" height="128" alt="OpenNOW PS5 app icon" />
</p>

<h1 align="center">OpenNOW PS5</h1>

<p align="center">
  Native GeForce NOW cloud gaming on PlayStation 5.<br />
  Original PS5 port by <a href="https://github.com/Portablelle">Portablelle</a>.<br />
  Development continues at <a href="https://github.com/OpenCloudGaming">Open Cloud Gaming</a>.
</p>

<p align="center">
  <a href="https://github.com/OpenCloudGaming/OpenNOW-PS5/releases"><strong>Downloads</strong></a> ·
  <a href="#install">Installation</a> ·
  <a href="#build-and-test">Build from source</a> ·
  <a href="https://github.com/OpenCloudGaming/OpenNOW-PS5/issues">Report an issue</a> ·
  <a href="CONTRIBUTING.md">Contribute</a>
</p>

<p align="center">
  <a href="https://github.com/OpenCloudGaming/OpenNOW-PS5/actions/workflows/tooling.yml"><img src="https://github.com/OpenCloudGaming/OpenNOW-PS5/actions/workflows/tooling.yml/badge.svg" alt="Host validation" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue" alt="License: GPL-3.0-or-later" /></a>
  <img src="https://img.shields.io/badge/platform-PS5-006FCD" alt="Platform: PS5" />
  <img src="https://img.shields.io/badge/status-beta-brightgreen" alt="Status: beta" />
</p>

OpenNOW PS5 lets you sign in to NVIDIA, browse the GeForce NOW catalog, and stream games with native hardware video decoding, GPU presentation, and DualSense controls. It builds on the public [OpenNOW](https://github.com/OpenCloudGaming/OpenNOW) projects.

**Credit for the original PS5 port and the base this repository builds on goes to [Portablelle](https://github.com/Portablelle).** He started the project in [Portablelle/OpenNOW-PS5](https://github.com/Portablelle/OpenNOW-PS5). This repository continues his work under Open Cloud Gaming.

**This is a fully functional, console-tested beta.** It requires a PS5 that can run native homebrew. It is not a retail PlayStation application and is not affiliated with Sony or NVIDIA. Firmware and loader coverage is still limited; please report any problem you hit.

## Downloads

**[Open Cloud Gaming releases](https://github.com/OpenCloudGaming/OpenNOW-PS5/releases)** is the download location for new versions. Development, issues, and pull requests now live in **[OpenCloudGaming/OpenNOW-PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5)**.

The latest release is **[0.4.9](https://github.com/OpenCloudGaming/OpenNOW-PS5/releases/tag/0.4.9)**, with native content version `00.004.009`. When NVIDIA refuses a launch because your account doesn't own the chosen store version, the failure screen no longer offers a problem report: it isn't an OpenNOW bug, and the screen already says what to change. Download `OpenNOW-PS5-0.4.9.zip` and `SHA256SUMS` from that release's Assets section. The manifest and the source archive are also there.

Older releases, up to 0.1, are still available from the [previous repository](https://github.com/Portablelle/OpenNOW-PS5/releases). They come from a separate development history. They do **not** include this repository's newer signaling and sandbox-login fixes, and their controls and setup can differ. Follow the notes attached to the version you download. A matching PS5 content-version number does not mean that two packages contain the same code.

## Screenshots

| Library | Store |
| --- | --- |
| ![Library with cover art, store marks and the focused game panel](docs/screenshots/library.jpg) | ![GeForce NOW catalog grid](docs/screenshots/browse.jpg) |
| **Game details** | **Sign in** |
| ![Game details with store selection, Play and Add to Home Screen](docs/screenshots/detail-action.jpg) | ![NVIDIA device-code sign-in with QR code](docs/screenshots/signin-code.jpg) |
| **Streaming settings** | **Input & controllers** |
| ![Streaming settings](docs/screenshots/settings-stream.jpg) | ![Controller dead zones, vibration and mouse sensitivity](docs/screenshots/settings-controller.jpg) |
| **Queue** | **Home-screen tile created** |
| ![Session queue stage](docs/screenshots/queued.jpg) | ![Add to Home Screen result](docs/screenshots/tile-success.jpg) |

Screenshots come from the host preview renderer (`tools/preview-port.sh`) with live GeForce NOW cover art.

## What works

- A controller-first interface that follows OpenNOW's console mode, with store brand marks and frame-time animation.
- NVIDIA device-code sign-in, saved login, and automatic credential renewal, including renewal during a stream.
- Separate account Library and Store sections, real cover art, search, session allocation, queue progress, and cancellation.
- Session resume after an app restart, and detection of a session that is already running.
- Home-screen tiles that launch one game directly (see below).
- Two streaming engines: the native **classic** NVIDIA streamer, which GeForce NOW grants up to **3840 × 2160 at 120 FPS** and HDR on an Ultimate account, and **WebRTC**, which GeForce NOW caps at 1440p120. Auto tries classic first and falls back to WebRTC if classic fails before the first frame. See [the classic streamer](docs/CLASSIC_STREAMER.md).
- Native H.264 and HEVC Main10 video decoding, HDR output that follows the stream, GPU presentation, and stereo Opus audio.
- Loss recovery on the classic stream: FEC repair, retransmission requests (NACK), then picture refresh.
- DualSense gamepad input with rumble on both engines, a vibration test, adjustable stick dead zones, vibration and mouse sensitivity, an optional Cross/Circle swap, touchpad mouse controls with the touchpad click as Select, and an in-game keyboard.
- A USB or Bluetooth keyboard and mouse forwarded to the game during a stream.
- Streaming presets and custom resolution, FPS, bitrate, codec, engine, and hardware/software decoding settings.
- A stream statistics line (Options + R3): resolution, codec, FPS received/decoded/shown, bitrate, losses and HDR/SDR state.
- Bounded on-disk artwork caching that survives app restarts.
- Qualified asynchronous UHD Main10 decoding with owned input buffers and GPU surface leases.

On the classic streamer, console tests ran 3840 × 2160 HEVC Main10 SDR at a steady **120 FPS** with no lost frames or decode errors over 2–3 minute sessions, and HDR (BT.2020/PQ) on Indiana Jones and the Great Circle. An earlier WebRTC test presented 3840 × 2160 Main10 SDR at about 92 FPS and 51–52 Mb/s for more than 19 minutes. See [stream quality and measurements](docs/STREAM_QUALITY.md) and [the classic streamer](docs/CLASSIC_STREAMER.md) for the test conditions.

### Known limits

- **120 FPS over long sessions and HDR across many games are not validated yet.** A selected profile or HDMI output mode is not proof of the stream's actual format or frame rate.
- The server can supply a different resolution, frame rate, bitrate, or dynamic range from the requested profile. `media.log` records the requested and accepted profiles at each stream start.
- WebRTC streams are capped at 1440p120 by GeForce NOW. Settings > Streaming only offers the sizes and frame rates the account's plan allows (read from NVIDIA's membership service, which also gives the plan, play time left and cloud storage shown in Settings > Account). When NVIDIA lists no limits, every profile the PS5 decodes stays available. On a non-Ultimate account, Auto still relies on GeForce NOW refusing the classic request and falls back to WebRTC.
- Classic streamer: HDR10 static metadata is not forwarded to the PS5 output (no known app-callable PS5 API for it; see [HDR10 static metadata](docs/CLASSIC_STREAMER.md#hdr10-static-metadata-research-not-forwarded)), and NACK has not yet been seen recovering real losses live.
- The deeper decode pipeline applies to qualified UHD Main10. H.264 still uses depth one.
- 5.1 and 7.1 audio are experimental. A classic 5.1 session has been seen receiving six independent channels; WebRTC surround, 7.1, and the 7.1 side/back order on the PS5 port are not yet verified, and NVIDIA may still send stereo. Broader game, display, firmware, and loader compatibility needs testing.
- Software decoding supports H.264 SDR only. Hardware H.264 and HEVC Main10 modes are offered only after startup qualification. AV1 is not implemented; the current [PS5_Vulkan video limitations](https://github.com/mihawk-99/PS5_Vulkan/blob/f3cbf875f89978deae9f855b9be2610cec2818ae/docs/CTS_GAPS.md) do not provide an alternative decoder.

## Game home-screen tiles

OpenNOW accepts standard PS5 forwarder tiles that launch one GeForce NOW
catalog variant directly, using saved login and stream settings. This needs
ShadowMountPlus and either the standard launcher or a compatible elfldr.
Creation, listing, and removal use a bundled independent installer through
elfldr on port 9021. Tiles stream over that socket without sandbox discovery.
OpenNOW stays sandboxed, including its fonts, certificates,
GPU startup, and saved data. See [title forwarding](docs/TITLE_FORWARDING.md) for the argv
contract, permission requirements, API, and remaining console tests.

## Install

You need a compatible native-homebrew PS5 environment, a GeForce NOW account with access to the games and streaming modes you want, and a suitable display. This is a **directory package**, not a retail PKG installer.

1. Download the application ZIP and `SHA256SUMS` from the [release page](https://github.com/OpenCloudGaming/OpenNOW-PS5/releases) and read the notes for that version.
2. Run `sha256sum <downloaded-file.zip>` on Linux or `shasum -a 256 <downloaded-file.zip>` on macOS. Compare the result with the ZIP's entry in `SHA256SUMS`.
3. Close OpenNOW before replacing an installation. Keep a backup outside directories scanned by the loader, so a duplicate title ID cannot become the registered installation.
4. Extract the archive and install the complete `PPSA99082` folder through a compatible native homebrew directory loader, such as ShadowMountPlus. Follow the loader's registration procedure and make sure another app does not use that title ID.
5. Open the app and use the NVIDIA authorization page and code shown on screen to sign in. On current development builds, check that the app reports the NVIDIA account is saved before closing it.

Current development builds need no `launch-age.txt` setup. If the home-screen icon or background stays stale after an update, use the loader's supported refresh or re-registration procedure.

## Controls

These mappings describe the current development build, not every legacy release. During gameplay, normal gamepad input goes to the streamed game.

| Control | Menu action |
| --- | --- |
| Cross | Sign in, open game details, or activate the selected control |
| D-pad | Move through games or Settings controls |
| L1 / R1 | Switch top-level Library, Store, and Settings sections |
| Square | Refresh Library/Store; Revert a settings draft |
| Triangle | Open catalog search; Add to Home Screen in game details |
| Circle | Back or Cancel inside a screen/dialog; close the app at the top level |
| Options | Save a valid stream-settings draft; submit catalog search |
| Options + touchpad | Stop streaming, cancel queueing, or retry session cleanup |

Move past the edge of a game page to load the next or previous page. In game details, choose a store and a preset or your saved default, then press Cross to play. That one-off choice does not overwrite the saved default. Sign-out is in **Settings → Account**, with confirmation; L1 + R1 no longer signs out.

In catalog search, use the D-pad to select a character and Cross to type it. Square deletes a character, Triangle clears the text, Options submits, and Circle cancels.

During streaming, sliding a finger on the touchpad moves the mouse. By default a touchpad click sends gamepad Back/View (Select), since the PS5 keeps the Create button for captures. **Options + L3** switches the click to the mouse for the current stream (a notice shows the mode): one finger is left-click, two fingers right-click; press it again to switch back. The default is **Settings → Input & controllers → Touchpad click sends Select**. In launcher mouse mode the click is always a mouse click. **Options + Triangle** opens or closes the in-game keyboard, and **Options + Square** sends gamepad Back/View. In the keyboard, Cross presses a key, Square is Backspace, Triangle is Space, L1 toggles Shift, and Circle closes the keyboard. The keyboard overlays the video; typed text is not echoed or logged. Options can reach the game before the second button of a shortcut is pressed.

A USB or Bluetooth keyboard and mouse connected to the PS5 reach the game during streaming, at the same time as the DualSense, as with GeForce NOW on a PC: use either at any moment and the game switches on its own. They are not used in the OpenNOW menus. The left, right, middle and side (back and forward) buttons, motion and the vertical wheel are forwarded. Keys are sent by physical position. A PS5 set to French asks the cloud PC for French AZERTY (`fr-FR`); every other system language keeps US QWERTY, because the in-game on-screen keyboard can type correctly only in those two layouts. On a French console the on-screen keyboard sends AZERTY keys for the characters it shows. The keyboard does not report its layout over USB, so a QWERTY keyboard on a French console types as AZERTY. OpenNOW reads the system language when it starts: after changing it, restart OpenNOW, then start a new session.

**Options + R3** toggles launcher mouse mode, with the stream statistics line at the top of the screen. Use the right stick to move, R2/L2 for left/right clicks and dragging, the D-pad to scroll, Square to cycle pointer speed, and Triangle to open the keyboard. The touchpad mouse still works. Launcher mode suppresses ordinary gamepad input until you exit it. The pointer comes from the cloud stream, not a local position estimate.

### Custom stream settings and artwork cache

**Settings → Network** selects **Automatic (NVIDIA)** or a manual region from NVIDIA's current list. Left/right changes and saves the preference immediately; Refresh reloads the available regions. Existing settings files migrate to Automatic. The choice applies to new sessions, including game home-screen tiles; resuming a session keeps its existing server. If a manual region is unavailable, choose another region or Automatic.

The Network pane shows the regional endpoint and the last allocated streaming server. The allocated server also appears while connecting and in the in-game keyboard/mouse overlay. These can be different addresses. Automatic uses NVIDIA's routing; the app does not currently measure or rank region latency.

In **Settings → Streaming**, left/right changes a value; Cross opens a digit editor for resolution, FPS, or bitrate. L1/R1 choose common values inside those editors. Options saves, Square reverts, and unsaved changes remain when leaving the pane. Saved settings apply to the next session, not an already-running game.

The application allows even dimensions from 320×180 up to 3840×2160 and integer frame rates from 30–120 with qualified hardware decoding. Software H.264 is limited to 1920×1080 and 30–60 FPS. The bitrate limit is 4–100 Mb/s. Hardware availability and the current output can narrow those ranges; invalid or unqualified combinations cannot be saved. These are request limits, not guarantees of server acceptance or sustained performance. Video keeps its aspect ratio instead of stretching non-16:9 resolutions.

**Streaming engine** chooses Auto, Classic or WebRTC. Classic needs hardware decoding. Auto is the default and suits most uses; choose WebRTC if classic misbehaves on your network.

**Settings → Input & controllers** holds the stick dead zones, vibration and mouse sensitivity, persistent in-game settings, **Swap Cross and Circle in games**, **Touchpad click sends Select**, and **Test vibration**.

Hardware H.264 requires fixed-resolution streaming. When switching from an adaptive configuration, the app asks before changing that policy. HEVC Main10 SDR and HDR have separate runtime qualification paths. Existing preset-only settings files are migrated without changing the saved NVIDIA login.

**Settings → Cover art & cache** controls persistent artwork storage under `/download0/opennow/artwork`. The cache has a 64 MiB budget and at most 128 images, with oldest-access eviction. Larger images can remain memory-only. Turning saving off retains existing disk content; Clear removes only cache files, even while saving is off. It does not remove your login, stream settings, or NVIDIA Library entries.

**Settings → Display & audio** chooses the audio layout asked of NVIDIA: Stereo (the default), 5.1, 7.1, or Auto (the widest layout the startup AudioOut probe accepted). Surround is experimental. The pane also has a **Speaker test** that plays a burst on each output channel in turn, and shows the layout the last session requested and actually received. During a classic stream, the launcher overlay (Options + R3) shows a per-channel level line, and `classic-stream.log` records the levels every second (`CLASSIC-AUDIO levels`). See [the original PS5 upstream audit](docs/PS5_UPSTREAM_SYNC.md) for the imported functionality and verification limits.

## Privacy and saved login

The app saves NVIDIA credentials and its device identity in **`/download0/opennow/account.bin`**, inside the title's writable sandbox. Earlier builds attempted to use `/data/opennow`. If an existing legacy account file is readable, the app continues using it without copying or deleting it. Otherwise, sign in once to create the sandbox account file.

The account file has owner-only permissions but is **not encrypted**. Keep it private. Ordinary app closure and replacement of application files retain the saved login. Removing the title or clearing its download data can erase it. Full console-reboot persistence still needs live validation.

The app restores and renews the login automatically. Temporary network failures retain the credentials and retry. NVIDIA can require sign-in again if credentials expire or are revoked. The UI shows whether the account is saved. **Settings → Account → Sign out** removes the saved login after confirmation; closing the app or stopping a game does not.

Private diagnostics also live under `/download0/opennow` (`media.log`, and `classic-stream.log` for the classic streamer); an explicit local marker enables a short troubleshooting video capture. **Do not upload this directory, account files, or unredacted session logs in an issue.** Public source and release packages exclude credentials, personal configuration, console dumps, and captured gameplay.

When a game doesn't start, the stream ends, or a cloud session can't be stopped, the failure screen offers **△ Send a report**. It sends only when you press it, and no account is needed. The report holds the OpenNOW version, firmware, plan, the stream settings of that launch, the error shown, and the newest lines of the three logs, with anything that looks like a credential cut out first. It never holds the account file or session file. The console shows a code (`OPN-XXXXXX`). Each time OpenNOW starts and you sign in, it checks the reports this console sent, and the home screen says when one is fixed or has a reply; to check again later, restart the app. Reports are kept for 30 days. See [server/reports](server/reports/README.md).

## Build and test

Clone the active repository:

```sh
git clone https://github.com/OpenCloudGaming/OpenNOW-PS5.git
cd OpenNOW-PS5
```

Host tests use synthetic fixtures and need no console or NVIDIA account. Install Clang or GCC (11 or later) with AddressSanitizer and UndefinedBehaviorSanitizer support, Python 3, Perl (the classic tests generate mbedTLS sources), `glslang-tools`, and development headers for libcurl, EGL, OpenGL, Opus, mbedTLS, libsrtp2, and usrsctp. On Ubuntu, these headers come from `libcurl4-openssl-dev libegl-dev libgl-dev libopus-dev libmbedtls-dev libsrtp2-dev libusrsctp-dev`. Then run:

```sh
CC=clang CXX=clang++ bash tools/test-port.sh
```

To build the native GPU package on a Linux Docker host:

```sh
bash tools/gpu/build-local.sh
```

The build retrieves and verifies pinned public dependencies and writes `dist/PPSA99082` and `dist/manifest.json`. It does not deploy to a console. No proprietary Sony SDK or firmware module is included. Passing host tests and a native build does not prove live streaming works on a PS5.

For a synthetic catalog preview on Linux or macOS:

```sh
bash tools/preview-port.sh
```

Screen images are written to `build/preview/`, with the Library also at `build/preview.png`. Linux needs Python Pillow; macOS uses `sips`. The preview downloads public artwork and uses fixture account/settings data, not an authenticated session or video stream.

See [contributing](CONTRIBUTING.md) for the development workflow, [native hardware video](docs/NATIVE_HARDWARE_VIDEO.md) for the GPU path, and [development build notes](docs/DEVELOPMENT_BUILDS.md) for launch recovery, signaling fixes, and the alternative SSH build workflow.

## Documentation

| Guide | Contents |
| --- | --- |
| [Stream quality](docs/STREAM_QUALITY.md) | Profiles, measurements, and validation limits |
| [Classic streamer](docs/CLASSIC_STREAMER.md) | 4K120 and HDR through the native NVST protocol: design, engine setting, logs, loss recovery and limits |
| [Port status](docs/PORT_STATUS.md) | Implementation history and console results |
| [Development builds](docs/DEVELOPMENT_BUILDS.md) | Behavior changes since the original alpha |
| [Android upstream sync](docs/UPSTREAM_SYNC.md) | Reviewed fixes, ported behavior, and platform-specific exclusions |
| [Original PS5 upstream sync](docs/PS5_UPSTREAM_SYNC.md) | Launcher input, video overlays, multichannel audio, and retained local behavior |
| [Troubleshooting](docs/TROUBLESHOOTING.md) | Build, loader, and deployment checks |
| [Third-party notices](THIRD_PARTY_NOTICES.md) | Component licenses and source provenance |

Some tooling guides describe optional workflows inherited from the native application boilerplate. For the OpenNOW GPU package, start with the build command above and the notes for your release.

## Credits and license

[Portablelle](https://github.com/Portablelle) created the original PS5 port and established the base for this project. **The original PS5 work is his.** Development continues here under [Open Cloud Gaming](https://github.com/OpenCloudGaming), with the [original repository](https://github.com/Portablelle/OpenNOW-PS5) and its commit history preserved as the project's starting point.

Thanks also to the [OpenNOW](https://github.com/OpenCloudGaming/OpenNOW) and [OpenNOW-Switch](https://github.com/OpenCloudGaming/OpenNOW-Switch) authors and contributors for the authentication, streaming protocol, and transport foundations.

The PS5 platform, decoder, and GPU work also builds on ProsperoLight, public PS5 hardware-video research, Kodi PS5, ps5-opengl, and the native application boilerplate. Their roles, licenses, and source revisions remain in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), [upstream-lock.json](upstream-lock.json), and the source headers.

The combined native application is **[GPL-3.0-or-later](LICENSE)**. Third-party components retain their own licenses and notices. PlayStation, DualSense, NVIDIA, and GeForce NOW are trademarks of their respective owners.
