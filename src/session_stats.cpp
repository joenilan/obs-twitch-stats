#include "session_stats.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace twitchstats {
namespace {

constexpr std::size_t kMaxIdentifierBytes = 512;

bool validIdentifier(const std::string &value)
{
    if (value.empty() || value.size() > kMaxIdentifierBytes)
        return false;
    return std::none_of(value.begin(), value.end(), [](unsigned char c) {
        return c < 0x20 || c == 0x7f;
    });
}

bool canAdd(std::uint64_t current, std::uint64_t amount)
{
    return amount <= std::numeric_limits<std::uint64_t>::max() - current;
}

bool hasCounters(const State &value)
{
    return value.follows || value.subscriptionStarts || value.trialStarts ||
           value.giftRecipients || value.giftedSubscriptions || value.resubMessages ||
           value.bitsCheered || value.raids || value.raidViewers || value.chatMessages;
}

bool withinWindow(std::int64_t atMs, std::int64_t nowMs, std::int64_t windowMs)
{
    return atMs <= nowMs && nowMs >= 0 && atMs > nowMs - windowMs;
}

bool validState(const State &value)
{
    if (value.schemaVersion != 1 || value.startedAtMs < 0 || value.observedAtMs < 0 ||
        value.finishedAtMs < 0 || value.observedViewerMs < 0 || value.sampledPeak < 0 ||
        !std::isfinite(value.weightedViewerMs) || value.weightedViewerMs < 0.0 ||
        value.lastEventAtMs < 0 || value.viewerSamples.size() > kMaxViewerSamples ||
        value.processedEventIds.size() > kMaxProcessedEventIds ||
        value.chatSamples.size() > kMaxProcessedEventIds)
        return false;

    if (!value.hasSession) {
        return !value.live && value.broadcasterId.empty() && value.streamId.empty() &&
               value.startedAtMs == 0 && value.observedAtMs == 0 &&
               value.finishedAtMs == 0 && value.weightedViewerMs == 0.0 &&
               value.observedViewerMs == 0 && value.sampledPeak == 0 &&
               !value.viewerGapPending && !value.hasViewerGaps && !value.hasEventGaps &&
               !value.eventLimitReached && value.viewerSamples.empty() &&
               !hasCounters(value) && value.lastEventAtMs == 0 &&
               value.processedEventIds.empty() && value.chatSamples.empty();
    }

    if (!validIdentifier(value.broadcasterId) || !validIdentifier(value.streamId) ||
        value.observedAtMs < value.startedAtMs ||
        (value.live && value.finishedAtMs != 0) ||
        (!value.live && value.finishedAtMs < value.observedAtMs) ||
        (value.viewerGapPending && !value.hasViewerGaps) ||
        (value.eventLimitReached && !value.hasEventGaps))
        return false;

    std::int64_t previousAt = -1;
    for (const auto &sample : value.viewerSamples) {
        if (sample.atMs < value.observedAtMs || sample.atMs <= previousAt ||
            sample.viewers < 0 || sample.viewers > value.sampledPeak ||
            (!value.live && sample.atMs > value.finishedAtMs))
            return false;
        previousAt = sample.atMs;
    }

    if (value.viewerSamples.empty()) {
        if (value.observedViewerMs != 0 || value.weightedViewerMs != 0.0 ||
            value.sampledPeak != 0)
            return false;
    } else {
        const auto possibleDuration = value.viewerSamples.back().atMs - value.observedAtMs;
        if (value.observedViewerMs > possibleDuration)
            return false;
        const long double largestWeighted = static_cast<long double>(value.sampledPeak) *
                                            value.observedViewerMs;
        // Allow the insignificant rounding from a JSON double round-trip.
        if (static_cast<long double>(value.weightedViewerMs) >
            largestWeighted + std::max(1.0L, largestWeighted * 1e-12L))
            return false;
    }

    if (value.observedViewerMs == 0 && value.weightedViewerMs != 0.0)
        return false;

    std::unordered_set<std::string> ids;
    ids.reserve(value.processedEventIds.size());
    for (const auto &id : value.processedEventIds) {
        if (!validIdentifier(id) || !ids.insert(id).second)
            return false;
    }
    if (value.processedEventIds.empty()) {
        if (hasCounters(value) || !value.chatSamples.empty() || value.lastEventAtMs != 0)
            return false;
    } else if (value.lastEventAtMs < value.startedAtMs ||
               (!value.live && value.lastEventAtMs > value.finishedAtMs)) {
        return false;
    }

    const auto eventCount = static_cast<std::uint64_t>(value.processedEventIds.size());
    // Quantity fields (bits, gift amount, raid audience) may exceed event count.
    // Unit event counters may not, and each accepted event has one unit category.
    std::uint64_t unitEvents = 0;
    for (const auto counter : {value.follows, value.subscriptionStarts, value.trialStarts,
                               value.giftRecipients, value.resubMessages, value.raids,
                               value.chatMessages}) {
        if (counter > eventCount || !canAdd(unitEvents, counter))
            return false;
        unitEvents += counter;
    }
    if (unitEvents > eventCount || value.chatSamples.size() > value.chatMessages ||
        (value.eventLimitReached && value.processedEventIds.size() != kMaxProcessedEventIds))
        return false;

    previousAt = -1;
    for (const auto &chat : value.chatSamples) {
        if (!validIdentifier(chat.actorId) || chat.atMs < value.startedAtMs ||
            chat.atMs < previousAt || !withinWindow(chat.atMs, value.lastEventAtMs,
                                                   kActiveChatterWindowMs))
            return false;
        previousAt = chat.atMs;
    }
    return true;
}

} // namespace

bool SessionStats::beginSession(const std::string &broadcasterId,
                                const std::string &streamId,
                                std::int64_t startedAtMs,
                                std::int64_t observedAtMs)
{
    if (!validIdentifier(broadcasterId) || !validIdentifier(streamId) ||
        startedAtMs < 0 || observedAtMs < startedAtMs)
        return false;

    if (state_.hasSession && state_.broadcasterId == broadcasterId &&
        state_.streamId == streamId) {
        if (state_.startedAtMs != startedAtMs || observedAtMs < state_.observedAtMs ||
            (!state_.viewerSamples.empty() && observedAtMs < state_.viewerSamples.back().atMs))
            return false;
        if (!state_.live) {
            state_.hasViewerGaps = true;
            state_.viewerGapPending = true;
            state_.hasEventGaps = true;
        }
        state_.live = true;
        state_.finishedAtMs = 0;
        return true;
    }

    State next;
    next.hasSession = true;
    next.live = true;
    next.broadcasterId = broadcasterId;
    next.streamId = streamId;
    next.startedAtMs = startedAtMs;
    next.observedAtMs = observedAtMs;
    state_ = std::move(next);
    processedIds_.clear();
    return true;
}

bool SessionStats::sample(int viewers, std::int64_t fetchedAtMs)
{
    if (!state_.hasSession || !state_.live || viewers < 0 ||
        fetchedAtMs < state_.observedAtMs)
        return false;

    bool breakBefore = state_.viewerSamples.empty() || state_.viewerGapPending;
    if (!state_.viewerSamples.empty()) {
        const auto &previous = state_.viewerSamples.back();
        if (fetchedAtMs <= previous.atMs)
            return false;
        const auto duration = fetchedAtMs - previous.atMs;
        if (!state_.viewerGapPending && duration <= kMaxViewerIntervalMs) {
            state_.observedViewerMs += duration;
            state_.weightedViewerMs += static_cast<double>(previous.viewers) *
                                       static_cast<double>(duration);
        } else {
            state_.hasViewerGaps = true;
            breakBefore = true;
        }
    }

    state_.sampledPeak = std::max(state_.sampledPeak, viewers);
    state_.viewerSamples.push_back({fetchedAtMs, viewers, breakBefore});
    if (state_.viewerSamples.size() > kMaxViewerSamples)
        state_.viewerSamples.erase(state_.viewerSamples.begin());
    state_.viewerGapPending = false;
    return true;
}

void SessionStats::markViewerGap()
{
    if (state_.hasSession && state_.live) {
        state_.viewerGapPending = true;
        state_.hasViewerGaps = true;
    }
}

void SessionStats::markEventGap()
{
    if (state_.hasSession)
        state_.hasEventGaps = true;
}

void SessionStats::finish(std::int64_t nowMs)
{
    if (!state_.hasSession || !state_.live || nowMs < state_.observedAtMs ||
        (!state_.viewerSamples.empty() && nowMs < state_.viewerSamples.back().atMs) ||
        (!state_.processedEventIds.empty() && nowMs < state_.lastEventAtMs))
        return;
    state_.live = false;
    state_.finishedAtMs = nowMs;
}

bool SessionStats::event(const Event &value)
{
    if (!state_.hasSession || !validIdentifier(value.id) ||
        value.atMs < state_.startedAtMs ||
        (!state_.live && value.atMs > state_.finishedAtMs) ||
        (!value.sourceBroadcasterId.empty() && !validIdentifier(value.sourceBroadcasterId)) ||
        (!value.actorId.empty() && !validIdentifier(value.actorId)) ||
        processedIds_.find(value.id) != processedIds_.end())
        return false;

    std::uint64_t *target = nullptr;
    std::uint64_t amount = 1;
    switch (value.type) {
    case EventType::Follow:
        target = &state_.follows;
        break;
    case EventType::Subscription:
        target = value.isGift ? &state_.giftRecipients :
                 value.isTrial ? &state_.trialStarts : &state_.subscriptionStarts;
        break;
    case EventType::Gift:
        if (value.amount <= 0)
            return false;
        amount = static_cast<std::uint64_t>(value.amount);
        target = &state_.giftedSubscriptions;
        break;
    case EventType::Resub:
        target = &state_.resubMessages;
        break;
    case EventType::Cheer:
        if (value.amount <= 0)
            return false;
        amount = static_cast<std::uint64_t>(value.amount);
        target = &state_.bitsCheered;
        break;
    case EventType::Raid:
        if (value.amount < 0 || !canAdd(state_.raidViewers,
                                      static_cast<std::uint64_t>(value.amount)))
            return false;
        target = &state_.raids;
        break;
    case EventType::Chat:
        if (value.actorId.empty() || (!value.sourceBroadcasterId.empty() &&
                                     value.sourceBroadcasterId != state_.broadcasterId))
            return false;
        target = &state_.chatMessages;
        break;
    default:
        return false;
    }
    if (!canAdd(*target, amount))
        return false;

    if (state_.processedEventIds.size() >= kMaxProcessedEventIds) {
        state_.eventLimitReached = true;
        state_.hasEventGaps = true;
        return false;
    }

    processedIds_.insert(value.id);
    state_.processedEventIds.push_back(value.id);
    *target += amount;
    if (value.type == EventType::Raid)
        state_.raidViewers += static_cast<std::uint64_t>(value.amount);
    state_.lastEventAtMs = std::max(state_.lastEventAtMs, value.atMs);

    if (value.type == EventType::Chat &&
        withinWindow(value.atMs, state_.lastEventAtMs, kActiveChatterWindowMs)) {
        const auto position = std::upper_bound(
            state_.chatSamples.begin(), state_.chatSamples.end(), value.atMs,
            [](std::int64_t time, const ChatSample &chat) { return time < chat.atMs; });
        state_.chatSamples.insert(position, {value.atMs, value.actorId});
    }
    const auto oldestKept = std::upper_bound(
        state_.chatSamples.begin(), state_.chatSamples.end(),
        state_.lastEventAtMs - kActiveChatterWindowMs,
        [](std::int64_t time, const ChatSample &chat) { return time < chat.atMs; });
    state_.chatSamples.erase(state_.chatSamples.begin(), oldestKept);
    return true;
}

bool SessionStats::restore(const State &value)
{
    if (!validState(value))
        return false;
    std::unordered_set<std::string> restoredIds(value.processedEventIds.begin(),
                                               value.processedEventIds.end());
    state_ = value;
    processedIds_ = std::move(restoredIds);
    return true;
}

std::optional<double> SessionStats::average() const noexcept
{
    if (state_.observedViewerMs == 0)
        return std::nullopt;
    return state_.weightedViewerMs / static_cast<double>(state_.observedViewerMs);
}

std::optional<int> SessionStats::peak() const noexcept
{
    if (state_.viewerSamples.empty())
        return std::nullopt;
    return state_.sampledPeak;
}

std::int64_t SessionStats::observedDurationMs() const noexcept
{
    return state_.observedViewerMs;
}

std::size_t SessionStats::activeChatters(std::int64_t nowMs) const
{
    std::unordered_set<std::string> actors;
    for (const auto &chat : state_.chatSamples) {
        if (withinWindow(chat.atMs, nowMs, kActiveChatterWindowMs))
            actors.insert(chat.actorId);
    }
    return actors.size();
}

std::size_t SessionStats::messagesLastMinute(std::int64_t nowMs) const noexcept
{
    return static_cast<std::size_t>(std::count_if(
        state_.chatSamples.begin(), state_.chatSamples.end(), [nowMs](const ChatSample &chat) {
            return withinWindow(chat.atMs, nowMs, kMessageWindowMs);
        }));
}

} // namespace twitchstats
