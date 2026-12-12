# Windows build and package

This project builds a native x64 OBS dock. It uses OBS's Qt runtime and adds the missing **Qt WebSockets** module alongside the plugin DLL. It does not install another desktop app or a local web server.

The current dependency baseline in `buildspec.json` is **OBS 31.1.1** with the **2025-07-11 OBS dependency bundles**. That is a pinned build baseline, not a claim that these are the latest releases or that every installed OBS version uses the same Qt. Read the target OBS installation's version and Qt version before distributing a binary to it. WebSockets uses Qt private development interfaces, so this build enforces the same Qt major, minor, and patch version as Qt Core.

## Prerequisites

- Windows x64.
- Visual Studio 2022 or its Build Tools with **Desktop development with C++** and the MSVC v143 tools.
- A Windows SDK compatible with Visual Studio 2022, installed with the C++ build tools. The `windows-x64` preset selects the x64 architecture and lets Visual Studio choose an installed SDK; it does not pin an SDK version.
- CMake 3.28 or newer, with `cmake` and `ctest` accessible from PowerShell.
- Internet access for the pinned OBS source/dependency bundles and the matching Qt WebSockets source archive on the first build.

Use a Visual Studio developer PowerShell if the tools are not otherwise on PATH. No administrator privileges are needed to stage the package.

## Build

From the project directory:

```powershell
.\scripts\build-windows.ps1
```

For a distributable build with a default app registration:

```powershell
.\scripts\build-windows.ps1 -ClientId YOUR_PUBLIC_TWITCH_APP_CLIENT_ID
```

The Client ID is an application identifier, not a secret. Register the application with Twitch as **Public** for device-code login. Never embed a client secret or another application's Client ID. A build without `-ClientId` is supported: enter your registered Public app Client ID through the dock's app settings before authorizing Twitch.

Optional parameters:

```powershell
.\scripts\build-windows.ps1 `
  -ClientId YOUR_PUBLIC_TWITCH_APP_CLIENT_ID `
  -Configuration RelWithDebInfo `
  -Parallel 4 `
  -OutputDirectory C:\build-output\twitch-stats `
  -ObsDirectory 'C:\Program Files\obs-studio'
```

`-ObsDirectory` performs a read-only Qt version check. It does not install the plugin or launch/close OBS. A Qt version mismatch stops packaging and requires selecting matching build dependencies. The script supports `Release` and `RelWithDebInfo`; Debug OBS/Qt builds are outside this package configuration.

The script configures the `windows-x64` preset, builds, runs all registered CTest tests, stages installation into a new folder under `artifacts`, checks that the package contains x64 DLLs and matching Qt versions, and creates:

```text
artifacts/obs-twitch-stats-0.1.0-windows-x64.zip
```

The ZIP has one top-level folder, `obs-twitch-stats`. Its important contents are:

| Path inside the ZIP | Purpose |
| --- | --- |
| `obs-twitch-stats/bin/64bit/obs-twitch-stats.dll` | OBS plugin |
| `obs-twitch-stats/bin/64bit/Qt6WebSockets.dll` | Matching extra Qt module |
| `obs-twitch-stats/data/` | Plugin resources and build information |
| `obs-twitch-stats/data/third-party/qt-websockets/` | Qt notices, licenses, and module source archive |

Core, GUI, Widgets, and Network Qt DLLs are intentionally not copied into the package. Those come from OBS. `BUILD-INFO.json` records dependency versions, hashes and the build/test result; `obs_runtime_verified` remains false because building does not establish that OBS can load the plugin.

## How the missing Qt module is built

`cmake/twitch-websockets.cmake` runs after CMake has selected Qt Core and Network:

1. It looks for an installed **exact-version** Qt WebSockets development module.
2. If absent, it downloads the corresponding `qtwebsockets-everywhere-src-X.Y.Z.tar.xz` from Qt's official archive and verifies SHA256. Checksums for the validated 6.8.2 source and the 6.8.3 source are pinned; another selected version uses Qt's published checksum unless one is explicitly supplied.
3. It uses the selected Qt's own toolchain, BuildInternals, and private Core/Network headers to configure a separate child build. Quick, examples, tests, and documentation are disabled for that module.
4. It builds the release ABI and installs it into the build directory's `_deps` cache. It does not overwrite the original Qt installation.
5. It imports that module and installs its DLL next to the plugin. The source archive and licenses accompany the DLL.

The cache identity includes the Qt location, compiler, architecture, and generator. Reconfiguring performs an incremental child build. Detailed dependency logs are under `build_x64/_deps/qtwebsockets-<version>/<identity>/`.

For an offline or predownloaded source archive, configure manually first:

```powershell
cmake --preset windows-x64 `
  -DTWITCH_STATS_WEBSOCKETS_SOURCE_ARCHIVE=C:/downloads/qtwebsockets-everywhere-src-X.Y.Z.tar.xz `
  -DTWITCH_STATS_WEBSOCKETS_SHA256=THE_ARCHIVE_SHA256
.\scripts\build-windows.ps1
```

The source must match the selected Qt patch version and retain the official archive directory layout. If the dependency build reports missing private headers or BuildInternals, use a complete matching Qt development package. Do not substitute headers from another Qt version.

`TWITCH_STATS_BOOTSTRAP_WEBSOCKETS=OFF` disables downloading/building and requires a matching installed module. `TWITCH_STATS_FORCE_WEBSOCKETS_BOOTSTRAP=ON` is available for validating the source path even when WebSockets is already installed. The automatic bootstrap supports native builds only.

## Installation and release checks

For a standard Windows OBS installation, the package's `obs-twitch-stats` folder belongs under:

```text
C:\ProgramData\obs-studio\plugins\
```

Close OBS before manually replacing an installed plugin. Keep the two DLLs together in the supplied `bin\64bit` directory. OBS's Windows loader explicitly searches the plugin's directory for its dependencies, so no global PATH change or replacement of OBS's Qt libraries is needed. Portable or customized OBS installations should follow that installation's plugin layout.

Before calling a Windows package ready, verify it on the actual target OBS installation:

- OBS loads the plugin without an unresolved DLL or Qt-version error in its log.
- **Docks → Twitch Stats Dock** opens the native dock.
- Twitch device authorization, stored-token restart, and logout work.
- A real stream gives viewer samples; network interruption shows stale/incomplete observations, and recovery preserves the session.
- OBS can exit cleanly with the dock open.

The separate Qt module bootstrap was verified on Linux against Qt 6.8.2: it configured, compiled, installed into its isolated cache, linked into a small native program, and passed a CTest check that constructed a `QWebSocket`. The source hash matched Qt's published checksum. Those checks do not validate a Windows DLL or the Windows Credential Manager integration. The PowerShell packaging script has not been executed on Windows. Windows compilation and live OBS loading must be reported separately from Linux checks.

## Primary references

- [OBS plugin template](https://github.com/obsproject/obs-plugintemplate)
- [OBS 31.1.1 Windows dynamic-library loader](https://github.com/obsproject/obs-studio/blob/31.1.1/libobs/util/platform-windows.c)
- [Current OBS Windows loader](https://github.com/obsproject/obs-studio/blob/master/libobs/util/platform-windows.c)
- [Qt source archive](https://download.qt.io/archive/qt/)
- [Qt WebSockets source](https://code.qt.io/cgit/qt/qtwebsockets.git/)
- [Building Qt sources](https://doc.qt.io/qt-6/build-sources.html)
- [Twitch device-code authorization](https://dev.twitch.tv/docs/authentication/getting-tokens-oauth/#device-code-grant-flow)
