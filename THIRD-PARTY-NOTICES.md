# Third-party notices

## OBS Studio Plugin Template

The `cmake/common`, `cmake/windows`, `cmake/linux` and `cmake/macos` build helpers, and the original build preset/dependency layout, come from the [OBS Project's plugin template](https://github.com/obsproject/obs-plugintemplate). Retrieved December 12, 2026. License: GNU General Public License, version 2 or later; see the included `LICENSE`.

The original template dependency metadata used OBS 31.1.1 and the 2025-07-11 OBS dependency bundles. Those versioned downloads include hashes in `buildspec.json`; they are not a claim that those are the newest OBS release.

## Qt

The plugin uses Qt Core, Gui, Widgets, Network and WebSockets. It does not replace OBS's Qt runtime. If QtWebSockets is built as a separate matching module for Windows, its source and license notices are included with the staged plugin as described in the build guide. Qt source and license information: https://code.qt.io/ and https://www.qt.io/licensing/.

## Twitch

Twitch names and services belong to their respective owner. This is an independent OBS plugin project. API behavior follows Twitch's public documentation linked in README.md.
