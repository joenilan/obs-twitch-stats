# Development roadmap

## Product direction

The first release target is a native x64 OBS Studio dock for Windows. The dock uses its own Public Twitch application and an independent **Connect Twitch** button with device-code authorization.

The interface uses Qt Widgets inside OBS. Compact mode is on by default; expanded mode exposes the viewer graph, stream information, OBS output health and activity list. The development harness uses the same widget and controller as the plugin.

## Implemented and checked

- Native plugin entry point and dock lifecycle.
- Public-app Twitch device flow, token validation/rotation and EventSub client.
- Windows Credential Manager implementation; Linux development is memory-only.
- Conservative statistics engine with tests, atomic per-account/per-stream checkpoints and CSV export.
- Compact/expanded native Qt widget and screenshots of the actual widget using labeled sample fixtures.
- Windows build helper that adds the exact matching Qt WebSockets module without replacing OBS's core Qt DLLs.
- Full native Linux compilation and three passing test suites. See `VALIDATION.md`.

## Current release status

This is an initial source implementation. Linux compilation and offline tests are complete; a Windows package, Windows Credential Manager behavior, live Twitch authorization and real OBS loading still require validation. The default Twitch application Client ID is empty. See [the validation record](VALIDATION.md) for the exact completed checks and remaining gates.

## Next steps

1. Inspect the target Windows OBS version, architecture and bundled Qt version. Select compatible dependencies before building a DLL; the checked-in metadata is a pinned build baseline, not a compatibility claim for every OBS installation.
2. Register a Public Twitch OAuth application for this project. Configure its public Client ID for development and release builds. Do not embed a client secret or reuse another application's identity.
3. Run `scripts/build-windows.ps1` with Visual Studio 2022 and CMake, following [the Windows build guide](WINDOWS-BUILD.md). Resolve any Windows-specific compile, package or dependency-loading failures.
4. Load the package in a test OBS installation and verify the dock lifecycle, resize, shutdown and local output telemetry.
5. Exercise live Twitch sign-in, stored-token restart, expiry, revocation and disconnect. Check viewer observations and activity counters during a real stream, including OBS restarts and network interruptions.
6. Record Windows and live-service results separately from the existing Linux checks before publishing an install-ready release.

## Code map

- `src/plugin_main.cpp`: OBS lifecycle, output-health sampling and plugin config directory.
- `src/stats_controller.*`: state integration, polling, capabilities, stream boundaries, UI updates and export.
- `src/session_stats.*`: standard C++ accounting and deduplication; no Qt dependency.
- `src/session_store.*`: strict checkpoint encoding/decoding and atomic writes.
- `src/twitch_client.*`: OAuth, Helix and EventSub.
- `src/credential_store.*`: platform-specific token storage.
- `src/stats_dock.*`, `src/view_state.hpp`: actual native dock interface and view model.
- `src/preview_main.cpp`: offline visual fixtures, always labeled as sample data.
- `src/dev_main.cpp`: standalone development host for the real controller.
- `tests/`: accounting, persistence and offline protocol checks.

## Data guarantees to preserve

Viewer counts come from Twitch's Streams API, not chat membership. Failed requests remain stale or unavailable rather than becoming zero viewers or an offline observation. Sampled average and peak remain distinct from Twitch's whole-stream analytics. Gift bundles, gifted recipients, subscription starts and resub notices retain separate accounting. Restarts and dropped events produce explicit partial coverage. Previews and tests use labeled fixtures; live-service claims require corresponding validation evidence.
