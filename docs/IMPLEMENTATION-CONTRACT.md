# Implementation contract

Windows-first native OBS Studio dock using C++17, Qt6 Widgets/Network/WebSockets and OBS frontend API. No server process and no web UI. A standalone development harness uses the exact same Qt widget; sample data must be clearly identified.

The application uses its own registered Public Twitch OAuth app, device-code login, Windows Credential Manager token storage, serialized refresh, startup/hourly validation and EventSub WebSocket events. A developer client ID is required before a distributable build can sign in. Do not borrow OBS credentials.

Statistics must identify what was actually observed. Get Streams supplies viewer_count, stream id and started_at but no upstream measurement timestamp. UI says "Checked", never implies a fresh upstream measurement. Use 15-second polling and mark HTTP errors stale, never zero/offline. A valid empty result is offline. Sessions are keyed by broadcaster ID and stream ID, continue across OBS restarts, and track missing observation periods.

Sampled average uses the previous count weighted by elapsed time between successful same-stream observations. Exclude gaps over 45 seconds, explicit disconnects and periods before first observation. Show no average until an interval exists. Peak is sampled. Event counters are observed counts; never present them as complete billing data. Subscription starts, gift bundles and resub messages overlap and must stay separate. No revenue estimate. Shared Chat messages from another source channel are excluded from this channel's chat metrics.

EventSub must deduplicate message IDs, handle keepalive/reconnect/revocations, create subscriptions immediately after normal welcome and retain subscriptions on Twitch-directed reconnect. Unexpected disconnection creates an event coverage gap; missed events cannot be replayed. Missing scopes/failed event types display unavailable rather than zero.

Tests and previews use explicit fixtures. Credentials and local session files must not be committed to the repository. Record live Twitch and Windows OBS validation separately from offline protocol checks and native UI previews.
