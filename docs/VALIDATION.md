# Validation record — December 12, 2026

## Result

The initial source implementation builds as a native OBS plugin on the available Linux validation environment. It is **not yet a Windows release** and has not been tested against a live Twitch account.

## Checks completed

| Area | Result |
| --- | --- |
| Portable statistics engine | Passed C++17 tests with warnings as errors, including irregular timing, valid zero, delayed/missing samples, explicit gaps, stream changes, duplicate events, subscription/gift separation, Shared Chat filtering and bounded history. |
| Session persistence | Passed atomic checkpoint round-trip, resumed duplicate rejection, account isolation, missing intervals and corrupt-file rejection. |
| Twitch protocol behavior | Passed offline checks for form encoding, nanosecond timestamps, activation URLs, missing app ID, broadcaster isolation, malformed notifications, revoked capabilities, directed WebSocket handover and shutdown. No test made a live Twitch request or used a real credential. |
| Full native build | Compiled the core, native Qt dock, Twitch client, controller, development executables and OBS shared module. Qt 6.8.2; OBS development package 30.2.3.1; Linux x86_64. Compiler warnings are treated as errors by the inherited build configuration. |
| CTest | All three suites passed: session-statistics, session-persistence, twitch-protocol. |
| Native layout | Rendered the actual Qt widget offscreen and inspected compact views at 370 × 500 and 300 × 450, plus expanded/disconnected views. Compact primary metrics and eight activity counters fit without scrolling or horizontal clipping. |
| Missing Qt WebSockets bootstrap | Forced compilation of official Qt WebSockets 6.8.2 against matching Qt 6.8.2 private headers; SHA256 verified, isolated install succeeded, native QWebSocket probe and its CTest passed. |

The previews under `docs/previews` use explicitly labeled sample fixtures rather than live channel statistics. Validation used an isolated development environment. No Twitch account was connected during these checks.

## Still required before a Windows release

1. Inspect the target OBS version, architecture and bundled Qt version. The Windows build metadata currently follows the template baseline OBS 31.1.1 and the 2025-07-11 dependency bundles; adjust the dependencies if the target uses a different Qt patch version.
2. Register a Public Twitch application for this plugin, then provide its public Client ID. Use this project's own application identity and do not embed a client secret.
3. Run `scripts/build-windows.ps1` on Windows with Visual Studio 2022 and CMake. The script itself has been reviewed, but PowerShell/MSVC were unavailable in this validation environment.
4. Load the resulting x64 DLL in a test OBS installation. Check dock lifecycle, resize, shutdown and behavior while streaming.
5. Exercise device-code login, pending/expiry/cancel, Windows Credential Manager save/restore, token rotation and revoked authorization using the real app ID.
6. Check live viewer observations, follows, gift bundles, resub notices, cheers and chat. Restart OBS midstream; force an Internet interruption; verify partial coverage and no duplicated counters.

## Practical first-version limits

- Twitch's viewer-count freshness is outside the plugin's control. A faster fetch cadence does not make the underlying count more accurate.
- The sampled average/peak and observed activity totals cannot replace Twitch's internal Stream Summary.
- Unexpected EventSub disconnects and ambiguous stream-boundary windows can omit events; those periods are marked partial.
- Up to five seconds of uncheckpointed chat activity can be lost on a crash. Non-chat counted events and viewer samples are saved immediately.
- The graph retains 12,000 samples; the event deduplication history retains 100,000 IDs per session. Reaching the event cap pauses activity counting with an explicit warning.
- Windows Credential Manager and the Windows package still require validation on a Windows OBS installation.
