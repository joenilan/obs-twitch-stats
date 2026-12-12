# Twitch Stats Dock for OBS

A Windows-first native OBS Studio dock with a compact layout, Twitch device-code sign-in, and transparent live-session statistics.

**Status: initial source implementation, not an install-ready Windows release.** The native Qt interface, Twitch client and statistics code can be compiled and checked locally. A Windows build, a registered Public Twitch application Client ID, and real Twitch/OBS acceptance testing remain release gates. See `docs/VALIDATION.md` for exactly what was tested.

![Compact native Qt dock showing clearly labeled sample data](docs/previews/compact-370x500.png)

*Actual native Qt widget rendered in the Linux validation environment with sample data. Windows runtime and live Twitch acceptance testing remain pending.*

## The intended experience

1. Install the plugin and open **Docks → Twitch Stats Dock**.
2. Click **Connect Twitch**, then **Open Twitch**. Approve the displayed code on Twitch's own activation page.
3. The dock follows the connected account's live broadcast and remembers the connection using Windows Credential Manager.

The distributed application will contain its public Client ID. Ordinary users will not need to register developer applications or paste access tokens. The source build has an empty Client ID until the project's developer registers one; its Settings menu exposes a development-only app-ID field.

There is no hosted dashboard, local HTTP server, external companion process or borrowed OBS token. All networking runs inside the plugin. The standalone native development harness uses the same widget and controller, but is not required by the installed OBS plugin.

## What is included

- Compact view by default, fitting the primary metrics at 300 × 450 pixels. Expanded view adds the viewer graph, stream title/category, OBS output health and recent activity.
- Twitch-reported concurrent viewers, stream uptime, sampled average and sampled peak.
- Observed follows, subscription events, gifted subscriptions, resub notices, bits cheered and incoming raids.
- Active chatters over five minutes and messages over sixty seconds, filtered to the connected channel rather than other Shared Chat participants.
- Clear last-check time, unavailable states, reconnect status and partial observation coverage.
- Stream sessions identified by Twitch account and stream ID, atomic local checkpoints and duplicate-event protection across restarts.
- Viewer CSV export and a link to Twitch's own Stream Summary.
- OBS bitrate, active FPS and dropped-frame percentage in expanded view.

## Accuracy

The goal is reliable presentation and accounting. Twitch remains the source of the viewer count; this plugin cannot measure viewers earlier than Twitch reports them. The UI says **Checked**, because Get Streams does not provide a timestamp for Twitch's underlying measurement.

| Metric | Meaning |
| --- | --- |
| Viewers | Last successful Twitch `viewer_count` response; a real zero remains zero. |
| Sampled average | Previous observed count weighted by the elapsed time to the next successful sample. No initial backfill or extrapolation over interruptions. |
| Sampled peak | Highest fetched count; a spike between fetches may be missed. |
| Coverage | Time represented by valid sample intervals divided by broadcast duration. |
| Follows | Delivered follow events during the observed session. |
| Subscription events | Non-gift, non-trial `channel.subscribe` events; can include upgrades/conversions and are not payment transactions. |
| Gift subs sent | Gift-bundle totals; recipient subscription events are kept separate so they are not added twice. |
| Resub notices | Subscription announcements, not all automatic renewal charges. |
| Bits cheered | Bits from `channel.cheer`; not a sum of overlapping Bits event types. |
| Chatters · 5 min | Distinct accounts whose chat messages were observed in the most recent five minutes. These are not video viewers. |

Viewer requests normally run every 15 seconds. This is the plugin's fetch interval, not a claim about Twitch's update interval. Intervals over 45 seconds or with an explicitly observed error are excluded from the sampled average and shown as graph gaps. An HTTP error never becomes zero viewers or an offline result. Two valid empty responses confirm the end of a previously live session.

Twitch does not replay events lost during an unexpected EventSub disconnect. Such sessions remain marked partial. The dock does not invent missed follows, charges or chat messages, and does not calculate revenue. It also cannot reproduce Twitch's internal whole-stream analytics from its own sampled observations.

When a stream-online/offline event arrives before the Streams API reflects the change, activity assignment pauses until the broadcast identity is confirmed. Events in that ambiguous interval are omitted and the session is marked partial, so an activity event is not attributed to the wrong broadcast. Buffering and replaying that short transition window is a possible later improvement.

## Build

See [Windows build instructions](docs/WINDOWS-BUILD.md). The project reuses the OBS Project's plugin-template build helpers, with pinned OBS/Qt dependency metadata in `buildspec.json`. Windows requires Visual Studio 2022 C++ tools and CMake. Match the Qt runtime to the target OBS release before distributing binaries.

On a development machine with Qt6 Widgets, Network and WebSockets installed:

```sh
cmake -S . -B build -DBUILD_OBS_PLUGIN=OFF
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
```

`twitch-stats-dev` opens the real native controller and dock. On non-Windows development builds, credentials are kept only in memory. `twitch-stats-preview` is a separate offline visual fixture and visibly labels its sample data. Neither development executable is required for normal OBS operation.

The portable accounting tests can be built without Qt or OBS:

```sh
g++ -std=c++17 -Wall -Wextra -Wpedantic -Werror -Isrc \
  src/session_stats.cpp tests/session_stats_test.cpp -o session-stats-test
./session-stats-test
```

## Twitch application registration

Register one **Public** application for this project in the [Twitch developer console](https://dev.twitch.tv/console/apps). The Client ID is public and can be included in the released binary. Do not embed a client secret. Device-code authentication and refresh do not require one for a Public application.

The current implemented features request:

```text
moderator:read:followers
channel:read:subscriptions
bits:read
user:read:chat
```

Tokens stay in Windows Credential Manager and are excluded from session history and logs. Reauthorization may be needed after revocation, account changes or refresh-token inactivity expiry. Disconnect clears this plugin's local credentials; it does not change OBS's Twitch connection.

## Data and limits

The plugin uses its own OBS plugin configuration directory for `settings.ini` and hashed session JSON files. Both the counters and the processed event IDs are written in one atomic checkpoint. Chat events are checkpointed at most every five seconds; other counted events and viewer samples are checkpointed immediately. A crash can therefore lose up to five seconds of recent uncheckpointed chat observations; restarting marks coverage partial.

Viewer chart history retains the latest 12,000 samples, while aggregate average and peak retain earlier observations. This is approximately 50 hours of chart history at the default interval. CSV exports the retained samples. At 100,000 processed event IDs in one session, activity tracking stops with a visible warning rather than dropping deduplication history and risking inflated counts. These first-version limits should be revisited against real usage before a general release.

Local session files can include Twitch user IDs associated with recent chat activity and EventSub message IDs. No message bodies or access/refresh tokens are saved in them. This initial version does not automatically delete old sessions; removing its session directory clears local history.

## Sources

- [OBS frontend dock API](https://docs.obsproject.com/reference-frontend-api)
- [Official OBS plugin template](https://github.com/obsproject/obs-plugintemplate)
- [Twitch device-code authentication](https://dev.twitch.tv/docs/authentication/getting-tokens-oauth/#device-code-grant-flow)
- [Token validation](https://dev.twitch.tv/docs/authentication/validate-tokens/)
- [Token refresh](https://dev.twitch.tv/docs/authentication/refresh-tokens/)
- [Get Streams](https://dev.twitch.tv/docs/api/reference/streams/#get-streams)
- [EventSub WebSocket delivery and reconnects](https://dev.twitch.tv/docs/eventsub/handling-websocket-events/)
- [Channel event definitions](https://dev.twitch.tv/docs/eventsub/reference/channel/)
- [Chat event definitions](https://dev.twitch.tv/docs/eventsub/reference/chat/)

## License

GPL-2.0-or-later. The OBS plugin-template build helpers retain their upstream license. See `LICENSE` and `THIRD-PARTY-NOTICES.md`. Qt modules retain their applicable Qt licenses.
