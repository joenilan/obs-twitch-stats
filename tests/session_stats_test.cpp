#include "session_stats.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

namespace {
int checks = 0;

void check(bool condition, const char *expression, int line)
{
    ++checks;
    if (!condition) {
        std::cerr << "FAIL at line " << line << ": " << expression << '\n';
        std::exit(1);
    }
}
#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

void closeTo(double actual, double expected)
{
    CHECK(std::abs(actual - expected) < 1e-9);
}

twitchstats::Event event(const std::string &id, twitchstats::EventType type,
                         std::int64_t atMs, std::int64_t amount = 1)
{
    twitchstats::Event result;
    result.id = id;
    result.type = type;
    result.atMs = atMs;
    result.amount = amount;
    return result;
}

void weightedSamplesAndGaps()
{
    using namespace twitchstats;
    SessionStats stats;
    CHECK(!stats.average());
    CHECK(!stats.peak());
    CHECK(!stats.sample(10, 1'000));
    CHECK(stats.beginSession("100", "session-a", 0, 1'800'000));
    CHECK(stats.sample(10, 1'800'000));
    CHECK(!stats.average());
    CHECK(stats.peak() == 10);
    CHECK(stats.sample(20, 1'810'000));
    CHECK(stats.sample(50, 1'840'000));
    // 10 viewers for 10 seconds and 20 for 30; no 30-minute backfill.
    closeTo(*stats.average(), 17.5);
    CHECK(stats.observedDurationMs() == 40'000);
    CHECK(stats.peak() == 50);
    CHECK(!stats.sample(999, 1'840'000));
    CHECK(!stats.sample(999, 1'830'000));
    CHECK(!stats.sample(-1, 1'845'000));
    CHECK(stats.peak() == 50);
    stats.markViewerGap();
    CHECK(stats.state().live);
    CHECK(stats.state().viewerSamples.back().viewers == 50);
    CHECK(stats.sample(30, 1'850'000));
    CHECK(stats.observedDurationMs() == 40'000);
    CHECK(stats.state().hasViewerGaps);
    CHECK(stats.sample(40, 1'865'000));
    closeTo(*stats.average(), 1'150'000.0 / 55'000.0);
    CHECK(stats.sample(60, 1'911'000)); // >45 sec is excluded.
    CHECK(stats.observedDurationMs() == 55'000);
    CHECK(stats.sample(0, 1'926'000));  // Actual zero remains a live sample.
    CHECK(stats.state().live);
    CHECK(stats.state().viewerSamples.back().viewers == 0);
    CHECK(stats.observedDurationMs() == 70'000);
    stats.finish(1'940'000);
    CHECK(!stats.state().live);
    CHECK(stats.state().finishedAtMs == 1'940'000);
    CHECK(stats.observedDurationMs() == 70'000); // No tail extrapolation.
    CHECK(!stats.sample(100, 1'950'000));
}

void eventsAndSubscriptions()
{
    using namespace twitchstats;
    SessionStats stats;
    CHECK(stats.beginSession("100", "s", 10'000, 20'000));
    CHECK(!stats.event(event("early", EventType::Follow, 9'999)));
    CHECK(stats.event(event("f", EventType::Follow, 21'000)));
    CHECK(!stats.event(event("f", EventType::Follow, 21'000)));
    CHECK(stats.state().follows == 1);
    CHECK(stats.event(event("bundle", EventType::Gift, 22'000, 10)));
    for (int i = 0; i < 10; ++i) {
        auto recipient = event("gift-" + std::to_string(i), EventType::Subscription, 22'000);
        recipient.isGift = true;
        CHECK(stats.event(recipient));
    }
    CHECK(stats.state().giftedSubscriptions == 10);
    CHECK(stats.state().giftRecipients == 10);
    CHECK(stats.state().subscriptionStarts == 0);
    CHECK(!stats.event(event("bundle", EventType::Gift, 22'000, 10)));
    CHECK(stats.event(event("sub", EventType::Subscription, 23'000)));
    auto trial = event("trial", EventType::Subscription, 24'000);
    trial.isTrial = true;
    CHECK(stats.event(trial));
    CHECK(stats.event(event("resub", EventType::Resub, 24'500)));
    CHECK(stats.state().subscriptionStarts == 1);
    CHECK(stats.state().trialStarts == 1);
    CHECK(stats.state().resubMessages == 1);
    CHECK(stats.event(event("cheer", EventType::Cheer, 25'000, 500)));
    CHECK(stats.event(event("raid", EventType::Raid, 26'000, 42)));
    CHECK(stats.state().bitsCheered == 500);
    CHECK(stats.state().raids == 1);
    CHECK(stats.state().raidViewers == 42);
    CHECK(!stats.event(event("negative", EventType::Gift, 27'000, -4)));
    CHECK(!stats.event(event("zero", EventType::Cheer, 27'000, 0)));
    CHECK(!stats.event(event("", EventType::Follow, 27'000)));
    stats.finish(30'000);
    CHECK(!stats.event(event("after", EventType::Follow, 30'001)));
    CHECK(stats.event(event("late", EventType::Follow, 29'000)));
    CHECK(stats.state().follows == 2);
}

void chatWindowsAndSharedChat()
{
    using namespace twitchstats;
    SessionStats stats;
    CHECK(stats.beginSession("100", "s", 0, 0));
    auto addChat = [&stats](const std::string &id, const std::string &actor,
                            std::int64_t time, const std::string &source = "") {
        auto chat = event(id, EventType::Chat, time);
        chat.actorId = actor;
        chat.sourceBroadcasterId = source;
        return stats.event(chat);
    };
    CHECK(addChat("a1", "alice", 10'000));
    CHECK(addChat("b1", "bob", 20'000, "100"));
    CHECK(addChat("a2", "alice", 30'000));
    CHECK(!addChat("a2", "alice", 30'000));
    CHECK(!addChat("foreign", "outsider", 40'000, "999"));
    CHECK(!addChat("no-actor", "", 40'000));
    CHECK(stats.activeChatters(40'000) == 2);
    CHECK(stats.messagesLastMinute(40'000) == 3);
    CHECK(stats.messagesLastMinute(70'000) == 2); // Exact lower edge is excluded.
    CHECK(stats.messagesLastMinute(15'000) == 1); // Future samples excluded.
    CHECK(addChat("c1", "carol", 200'000));
    CHECK(addChat("late-chat", "dan", 190'000)); // Out-of-order delivery is valid.
    CHECK(stats.activeChatters(300'000) == 4);
    CHECK(stats.activeChatters(310'000) == 4); // Alice also spoke at 30s.
    CHECK(stats.activeChatters(330'000) == 2);
    CHECK(stats.messagesLastMinute(250'000) == 1);
    CHECK(stats.event(event("future-follow", EventType::Follow, 600'000)));
    CHECK(stats.state().chatSamples.empty());
    CHECK(stats.state().chatMessages == 5);
    CHECK(stats.activeChatters(600'000) == 0);
    CHECK(stats.messagesLastMinute(600'000) == 0);
    CHECK(stats.activeChatters(-1) == 0);
}

void checkpointResumeAndValidation()
{
    using namespace twitchstats;
    SessionStats original;
    CHECK(original.beginSession("100", "same", 1'000, 2'000));
    CHECK(original.sample(20, 2'000));
    CHECK(original.sample(40, 17'000));
    CHECK(original.event(event("persisted", EventType::Follow, 16'000)));
    auto chat = event("chat", EventType::Chat, 16'500);
    chat.actorId = "alice";
    CHECK(original.event(chat));

    SessionStats restored;
    CHECK(restored.restore(original.state()));
    CHECK(restored.beginSession("100", "same", 1'000, 25'000));
    restored.markViewerGap();
    restored.markEventGap();
    CHECK(restored.sample(80, 32'000));
    CHECK(restored.state().follows == 1);
    CHECK(restored.state().hasEventGaps);
    CHECK(restored.observedDurationMs() == 15'000);
    closeTo(*restored.average(), 20.0);
    CHECK(!restored.event(event("persisted", EventType::Follow, 16'000)));
    CHECK(restored.sample(60, 47'000));
    closeTo(*restored.average(), 50.0);
    CHECK(restored.activeChatters(50'000) == 1);

    auto malformed = restored.state();
    malformed.weightedViewerMs = std::numeric_limits<double>::quiet_NaN();
    CHECK(!restored.restore(malformed));
    CHECK(restored.state().streamId == "same");
    malformed = restored.state();
    malformed.processedEventIds.push_back("persisted");
    CHECK(!restored.restore(malformed));
    malformed = restored.state();
    malformed.viewerSamples.back().atMs = 100;
    CHECK(!restored.restore(malformed));
    malformed = restored.state();
    malformed.observedViewerMs = 999'999;
    CHECK(!restored.restore(malformed));
    malformed = restored.state();
    malformed.follows = 999'999;
    CHECK(!restored.restore(malformed));
    malformed = restored.state();
    malformed.schemaVersion = 999;
    CHECK(!restored.restore(malformed));
    CHECK(!restored.beginSession("100", "same", 1'001, 50'000));
    CHECK(!restored.beginSession("", "new", 50'000, 50'000));

    restored.finish(60'000);
    CHECK(!restored.state().live);
    SessionStats ended;
    CHECK(ended.restore(restored.state()));
    CHECK(ended.beginSession("100", "same", 1'000, 70'000));
    CHECK(ended.state().live);
    CHECK(ended.state().viewerGapPending);
    CHECK(ended.state().follows == 1);

    CHECK(ended.beginSession("100", "new", 100'000, 110'000));
    CHECK(ended.state().follows == 0);
    CHECK(ended.state().processedEventIds.empty());
    CHECK(!ended.peak());
    CHECK(!ended.average());
    CHECK(!ended.state().hasEventGaps);
    CHECK(!ended.event(event("old-event", EventType::Follow, 99'999)));
    CHECK(ended.beginSession("200", "new", 100'000, 110'000));
    CHECK(ended.state().broadcasterId == "200");
    CHECK(ended.restore(State{}));
    CHECK(!ended.state().hasSession);
    CHECK(!ended.average());
}

void boundariesAndBounds()
{
    using namespace twitchstats;
    SessionStats stats;
    CHECK(stats.beginSession("100", "s", 0, 0));
    CHECK(stats.sample(4, 0));
    CHECK(stats.sample(8, kMaxViewerIntervalMs));
    CHECK(stats.observedDurationMs() == kMaxViewerIntervalMs);
    closeTo(*stats.average(), 4.0);
    stats.finish(1); // Invalid earlier finish must not change live state.
    CHECK(stats.state().live);

    State atLimit = stats.state();
    atLimit.follows = kMaxProcessedEventIds;
    atLimit.lastEventAtMs = 45'000;
    atLimit.processedEventIds.reserve(kMaxProcessedEventIds);
    for (std::size_t i = 0; i < kMaxProcessedEventIds; ++i)
        atLimit.processedEventIds.push_back("event-" + std::to_string(i));
    CHECK(stats.restore(atLimit));
    CHECK(!stats.event(event("over-limit", EventType::Follow, 46'000)));
    CHECK(stats.state().eventLimitReached);
    CHECK(stats.state().hasEventGaps);
    CHECK(stats.state().follows == kMaxProcessedEventIds);
    CHECK(stats.state().processedEventIds.size() == kMaxProcessedEventIds);
    CHECK(!stats.event(event("event-0", EventType::Follow, 45'000)));
    SessionStats roundTrip;
    CHECK(roundTrip.restore(stats.state()));

    CHECK(stats.beginSession("100", "long", 0, 0));
    for (std::size_t i = 0; i < kMaxViewerSamples + 4; ++i)
        CHECK(stats.sample(i == 0 ? 100 : 10, static_cast<std::int64_t>(i) * 15'000));
    CHECK(stats.state().viewerSamples.size() == kMaxViewerSamples);
    CHECK(stats.peak() == 100); // Peak survives chart truncation.
    CHECK(stats.observedDurationMs() == static_cast<std::int64_t>(kMaxViewerSamples + 3) * 15'000);
    CHECK(roundTrip.restore(stats.state()));
    CHECK(roundTrip.peak() == 100);
}

} // namespace

int main()
{
    weightedSamplesAndGaps();
    eventsAndSubscriptions();
    chatWindowsAndSharedChat();
    checkpointResumeAndValidation();
    boundariesAndBounds();
    std::cout << "session_stats_test: " << checks << " checks passed\n";
    return 0;
}
