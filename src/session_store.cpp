#include "session_store.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <cmath>
#include <limits>
#include <utility>

namespace twitchstats {
SessionStore::SessionStore(QString directory) : directory_(std::move(directory)) {}

QString SessionStore::pathFor(const QString &broadcaster, const QString &stream) const
{
    const auto key = QCryptographicHash::hash((broadcaster + ":" + stream).toUtf8(),
                                            QCryptographicHash::Sha256).toHex();
    return QDir(directory_).filePath(QString::fromLatin1(key) + ".json");
}

QJsonObject SessionStore::encode(const State &s)
{
    QJsonObject j;
    j["schemaVersion"] = int(s.schemaVersion);
    j["hasSession"] = s.hasSession;
    j["live"] = s.live;
    j["broadcasterId"] = QString::fromStdString(s.broadcasterId);
    j["streamId"] = QString::fromStdString(s.streamId);
#define TIME(name) j[#name] = QString::number(s.name)
    TIME(startedAtMs); TIME(observedAtMs); TIME(finishedAtMs);
    TIME(observedViewerMs); TIME(lastEventAtMs);
#undef TIME
    j["weightedViewerMs"] = s.weightedViewerMs;
    j["sampledPeak"] = s.sampledPeak;
    j["viewerGapPending"] = s.viewerGapPending;
    j["hasViewerGaps"] = s.hasViewerGaps;
    j["hasEventGaps"] = s.hasEventGaps;
    j["eventLimitReached"] = s.eventLimitReached;
#define COUNT(name) j[#name] = QString::number(s.name)
    COUNT(follows); COUNT(subscriptionStarts); COUNT(trialStarts);
    COUNT(giftRecipients); COUNT(giftedSubscriptions); COUNT(resubMessages);
    COUNT(bitsCheered); COUNT(raids); COUNT(raidViewers); COUNT(chatMessages);
#undef COUNT
    QJsonArray samples, ids, chats;
    for (const auto &sample : s.viewerSamples)
        samples.append(QJsonArray{QString::number(sample.atMs), sample.viewers, sample.breakBefore});
    for (const auto &id : s.processedEventIds)
        ids.append(QString::fromStdString(id));
    for (const auto &chat : s.chatSamples)
        chats.append(QJsonArray{QString::number(chat.atMs), QString::fromStdString(chat.actorId)});
    j["viewerSamples"] = samples;
    j["processedEventIds"] = ids;
    j["chatSamples"] = chats;
    return j;
}

bool SessionStore::decode(const QJsonObject &j, State &out)
{
    State s;
    if (j["schemaVersion"].toInt(-1) != 1 || !j["hasSession"].isBool() ||
        !j["live"].isBool() || !j["broadcasterId"].isString() || !j["streamId"].isString())
        return false;
    s.hasSession = j["hasSession"].toBool();
    s.live = j["live"].toBool();
    s.broadcasterId = j["broadcasterId"].toString().toStdString();
    s.streamId = j["streamId"].toString().toStdString();
    bool ok = false;
#define TIME(name) s.name = j[#name].toString().toLongLong(&ok); if (!ok) return false
    TIME(startedAtMs); TIME(observedAtMs); TIME(finishedAtMs);
    TIME(observedViewerMs); TIME(lastEventAtMs);
#undef TIME
    if (!j["weightedViewerMs"].isDouble() || !j["sampledPeak"].isDouble()) return false;
    s.weightedViewerMs = j["weightedViewerMs"].toDouble();
    s.sampledPeak = j["sampledPeak"].toInt(-1);
#define FLAG(name) if (!j[#name].isBool()) return false; s.name = j[#name].toBool()
    FLAG(viewerGapPending); FLAG(hasViewerGaps); FLAG(hasEventGaps); FLAG(eventLimitReached);
#undef FLAG
#define COUNT(name) s.name = j[#name].toString().toULongLong(&ok); if (!ok) return false
    COUNT(follows); COUNT(subscriptionStarts); COUNT(trialStarts);
    COUNT(giftRecipients); COUNT(giftedSubscriptions); COUNT(resubMessages);
    COUNT(bitsCheered); COUNT(raids); COUNT(raidViewers); COUNT(chatMessages);
#undef COUNT
    if (!j["viewerSamples"].isArray() || !j["processedEventIds"].isArray() ||
        !j["chatSamples"].isArray()) return false;
    const auto samples = j["viewerSamples"].toArray();
    const auto ids = j["processedEventIds"].toArray();
    const auto chats = j["chatSamples"].toArray();
    if (samples.size() > int(kMaxViewerSamples) || ids.size() > int(kMaxProcessedEventIds) ||
        chats.size() > int(kMaxProcessedEventIds)) return false;
    for (const auto &value : samples) {
        const auto a = value.toArray();
        if (a.size() != 3 || !a[0].isString() || !a[1].isDouble() || !a[2].isBool()) return false;
        const auto at = a[0].toString().toLongLong(&ok);
        if (!ok || a[1].toDouble() < 0 || a[1].toDouble() > std::numeric_limits<int>::max() ||
            std::floor(a[1].toDouble()) != a[1].toDouble()) return false;
        s.viewerSamples.push_back({at, a[1].toInt(), a[2].toBool()});
    }
    for (const auto &value : ids) {
        if (!value.isString() || value.toString().size() > 256) return false;
        s.processedEventIds.push_back(value.toString().toStdString());
    }
    for (const auto &value : chats) {
        const auto a = value.toArray();
        if (a.size() != 2 || !a[0].isString() || !a[1].isString()) return false;
        const auto at = a[0].toString().toLongLong(&ok);
        if (!ok || a[1].toString().size() > 128) return false;
        s.chatSamples.push_back({at, a[1].toString().toStdString()});
    }
    SessionStats validator;
    if (!validator.restore(s)) return false;
    out = std::move(s);
    return true;
}

bool SessionStore::save(const SessionStats &stats, QString *error) const
{
    if (!stats.state().hasSession) return true;
    if (!QDir().mkpath(directory_)) {
        if (error) *error = "Could not create the local session folder.";
        return false;
    }
    const auto &s = stats.state();
    QSaveFile file(pathFor(QString::fromStdString(s.broadcasterId), QString::fromStdString(s.streamId)));
    const auto bytes = QJsonDocument(encode(s)).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

bool SessionStore::load(const QString &broadcaster, const QString &stream,
                        SessionStats &stats, QString *error) const
{
    QFile file(pathFor(broadcaster, stream));
    if (!file.exists()) return false;
    if (!file.open(QIODevice::ReadOnly) || file.size() > 32 * 1024 * 1024) {
        if (error) *error = "Could not read the saved session.";
        return false;
    }
    QJsonParseError parse;
    const auto json = QJsonDocument::fromJson(file.readAll(), &parse);
    State state;
    if (parse.error != QJsonParseError::NoError || !json.isObject() ||
        !decode(json.object(), state) ||
        state.broadcasterId != broadcaster.toStdString() || state.streamId != stream.toStdString() ||
        !stats.restore(state)) {
        if (error) *error = "Saved session is invalid; starting a new partial observation.";
        return false;
    }
    stats.markViewerGap();
    stats.markEventGap();
    return true;
}
}
