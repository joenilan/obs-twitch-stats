#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace twitchstats {

constexpr std::int64_t kMaxViewerIntervalMs = 45'000;
constexpr std::int64_t kActiveChatterWindowMs = 300'000;
constexpr std::int64_t kMessageWindowMs = 60'000;
constexpr std::size_t kMaxViewerSamples = 12'000;
constexpr std::size_t kMaxProcessedEventIds = 100'000;

struct ViewerSample {
    std::int64_t atMs = 0;
    int viewers = 0;
    bool breakBefore = false;
};

struct ChatSample {
    std::int64_t atMs = 0;
    std::string actorId;
};

enum class EventType { Follow, Subscription, Gift, Resub, Cheer, Raid, Chat };

struct Event {
    std::string id;
    EventType type = EventType::Follow;
    std::int64_t atMs = 0;
    std::int64_t amount = 1;
    std::string actorId;
    // Twitch sets this for messages originating in another Shared Chat channel.
    std::string sourceBroadcasterId;
    bool isGift = false;
    bool isTrial = false;
};

// Persist this value atomically: event IDs and counters are one checkpoint.
// All timestamps are UTC Unix milliseconds. Missing/unknown values are not zero
// viewer samples. The empty State is the only state with hasSession == false.
struct State {
    std::uint32_t schemaVersion = 1;
    bool hasSession = false;
    bool live = false;
    std::string broadcasterId;
    std::string streamId;
    std::int64_t startedAtMs = 0;
    std::int64_t observedAtMs = 0;
    std::int64_t finishedAtMs = 0;

    double weightedViewerMs = 0.0;
    std::int64_t observedViewerMs = 0;
    int sampledPeak = 0;
    bool viewerGapPending = false;
    bool hasViewerGaps = false;
    bool hasEventGaps = false;
    // Fail closed at the ID limit instead of forgetting deduplication history.
    bool eventLimitReached = false;
    std::vector<ViewerSample> viewerSamples;

    std::uint64_t follows = 0;
    std::uint64_t subscriptionStarts = 0; // Non-gift, non-trial starts, not payments.
    std::uint64_t trialStarts = 0;
    std::uint64_t giftRecipients = 0;     // Not added to giftedSubscriptions.
    std::uint64_t giftedSubscriptions = 0;
    std::uint64_t resubMessages = 0;      // Announcements, not billing renewals.
    std::uint64_t bitsCheered = 0;
    std::uint64_t raids = 0;
    std::uint64_t raidViewers = 0;
    std::uint64_t chatMessages = 0;
    std::int64_t lastEventAtMs = 0;
    std::vector<std::string> processedEventIds;
    // Only the most recent five minutes relative to the latest event are kept.
    std::vector<ChatSample> chatSamples;
};

class SessionStats {
public:
    // Reopening the same stream preserves its observations. A different stream
    // or broadcaster starts a clean session. Invalid input never replaces it.
    bool beginSession(const std::string &broadcasterId,
                      const std::string &streamId,
                      std::int64_t startedAtMs,
                      std::int64_t observedAtMs);
    bool sample(int viewers, std::int64_t fetchedAtMs);
    void markViewerGap();
    void markEventGap();
    // No final viewer interval is extrapolated beyond the last valid sample.
    void finish(std::int64_t nowMs);
    // Late deliveries within a finished session's timestamps remain eligible.
    bool event(const Event &value);

    const State &state() const noexcept { return state_; }
    // Rejected checkpoints leave the current state untouched. Call the gap
    // methods after loading if observations stopped while the process was down.
    bool restore(const State &value);

    std::optional<double> average() const noexcept;
    std::optional<int> peak() const noexcept;
    std::int64_t observedDurationMs() const noexcept;
    std::size_t activeChatters(std::int64_t nowMs) const;
    std::size_t messagesLastMinute(std::int64_t nowMs) const noexcept;

private:
    State state_;
    std::unordered_set<std::string> processedIds_;
};

} // namespace twitchstats
