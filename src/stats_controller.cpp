#include "stats_controller.hpp"
#include "stats_dock.hpp"
#include "twitch_client.hpp"
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QJsonObject>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QTextStream>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <limits>

#ifndef TWITCH_STATS_CLIENT_ID
#define TWITCH_STATS_CLIENT_ID ""
#endif

namespace twitchstats {
namespace {
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
qint64 timestamp(const QString &value)
{
    QString normalized = value;
    normalized.replace(QRegularExpression("\\.(\\d{3})\\d+(?=Z|[+-])"), ".\\1");
    const auto date = QDateTime::fromString(normalized, Qt::ISODateWithMs);
    return date.isValid() ? date.toMSecsSinceEpoch() : 0;
}
qint64 count(std::uint64_t value)
{
    return qint64(std::min(value, std::uint64_t(std::numeric_limits<qint64>::max())));
}
}

StatsController::StatsController(StatsDock *dock, QString dataDirectory, QObject *parent)
    : QObject(parent), dock_(dock), store_(QDir(dataDirectory).filePath("sessions"))
{
    QDir().mkpath(dataDirectory);
    settings_ = std::make_unique<QSettings>(QDir(dataDirectory).filePath("settings.ini"), QSettings::IniFormat);
    client_ = new TwitchClient(this);
    const auto appId = settings_->value("twitch/clientId", QString::fromLatin1(TWITCH_STATS_CLIENT_ID)).toString();
    client_->setClientId(appId);
    dock->setClientId(appId);
    dock->setCompact(settings_->value("ui/compact", true).toBool());
    connect(dock, &StatsDock::compactChanged, this, [this](bool compact) {
        settings_->setValue("ui/compact", compact);
    });
    poll_.setInterval(15000);
    paint_.setInterval(1000);
    checkpoint_.setInterval(5000);
    connect(&poll_, &QTimer::timeout, client_, &TwitchClient::requestStream);
    connect(&paint_, &QTimer::timeout, this, &StatsController::render);
    connect(&checkpoint_, &QTimer::timeout, this, [this] { if (dirty_) persist(); });
    connect(dock, &StatsDock::connectRequested, this, [this] {
        if (client_->clientId().isEmpty()) {
            dock_->showAuthMessage("This development build needs a Public Twitch app Client ID in Settings before connecting.");
            return;
        }
        client_->beginDeviceLogin();
    });
    connect(dock, &StatsDock::cancelLoginRequested, client_, &TwitchClient::cancelDeviceLogin);
    connect(dock, &StatsDock::disconnectRequested, client_, &TwitchClient::disconnectAccount);
    connect(dock, &StatsDock::refreshRequested, client_, &TwitchClient::requestStream);
    connect(dock, &StatsDock::clientIdChanged, this, [this](const QString &id) {
        client_->disconnectAccount();
        settings_->setValue("twitch/clientId", id.trimmed());
        settings_->sync();
        client_->setClientId(id.trimmed());
        dock_->setClientId(id.trimmed());
    });
    connect(dock, &StatsDock::summaryRequested, this, [this] {
        if (!login_.isEmpty()) QDesktopServices::openUrl(QUrl("https://dashboard.twitch.tv/u/" + login_ + "/analytics/stream-summary"));
    });
    connect(dock, &StatsDock::exportRequested, this, &StatsController::exportCsv);
    connect(client_, &TwitchClient::deviceCodeReady, dock, &StatsDock::showDeviceCode);
    connect(client_, &TwitchClient::authStateChanged, this, [this](const QString &, const QString &message) {
        if (stopped_) return;
        if (!view_.authenticated) view_.status = message;
        if (dock_) dock_->showAuthMessage(message);
    });
    connect(client_, &TwitchClient::accountReady, this, [this](const QString &id, const QString &login, const QString &display) {
        if (stopped_) return;
        if (broadcasterId_ != id) {
            persist();
            stats_ = SessionStats{};
            activity_.clear();
            eventTypes_.clear();
            failedTypes_.clear();
            view_ = ViewState{};
            boundaryPending_ = false;
            boundaryDiscardedEvents_ = false;
            expectedStreamId_.clear();
        }
        broadcasterId_ = id;
        login_ = login;
        view_.authenticated = true;
        view_.account = display.isEmpty() ? login : display;
        view_.status = "Checking Twitch";
        eventEverConnected_ = false;
        poll_.start();
        client_->requestStream();
        render();
    });
    connect(client_, &TwitchClient::loggedOut, this, [this] {
        poll_.stop();
        stats_.markViewerGap();
        stats_.markEventGap();
        persist();
        stats_ = SessionStats{};
        view_ = ViewState{};
        broadcasterId_.clear();
        login_.clear();
        activity_.clear();
        eventTypes_.clear();
        failedTypes_.clear();
        eventEverConnected_ = false;
        boundaryPending_ = false;
        boundaryDiscardedEvents_ = false;
        expectedStreamId_.clear();
        storageWarning_.clear();
        render();
    });
    connect(client_, &TwitchClient::streamResult, this, &StatsController::streamResult);
    connect(client_, &TwitchClient::eventReceived, this, &StatsController::processEvent);
    connect(client_, &TwitchClient::requestFailed, this, [this](const QString &subsystem, const QString &message) {
        if (stopped_) return;
        if (subsystem == "stream" || subsystem == "streams") {
            stats_.markViewerGap();
            view_.stale = true;
            view_.status = "Twitch check failed — keeping last known values";
        } else if (subsystem == "storage") {
            storageWarning_ = message;
            view_.eventStatus = message;
            if (dock_) dock_->showAuthMessage(message);
        } else if (!view_.authenticated) {
            if (dock_) dock_->showAuthMessage(message);
        }
        dirty_ = true;
        render();
    });
    connect(client_, &TwitchClient::eventCoverageChanged, this, [this](bool connected, const QString &detail) {
        view_.eventsConnected = connected;
        view_.eventStatus = detail;
        if (!connected && eventEverConnected_) stats_.markEventGap();
        if (connected) eventEverConnected_ = true;
        dirty_ = true;
        render();
    });
    connect(client_, &TwitchClient::capabilitiesChanged, this, [this](const QStringList &supported, const QStringList &failed) {
        eventTypes_ = QSet<QString>(supported.begin(), supported.end());
        failedTypes_ = QSet<QString>(failed.begin(), failed.end());
        if (!failed.isEmpty()) stats_.markEventGap();
        dirty_ = true;
        render();
    });
}

StatsController::~StatsController() { shutdown(); }
void StatsController::start()
{
    stopped_ = false;
    paint_.start();
    checkpoint_.start();
    render();
    client_->restoreSession();
}
void StatsController::shutdown()
{
    if (stopped_) return;
    stopped_ = true;
    poll_.stop(); paint_.stop(); checkpoint_.stop();
    stats_.markViewerGap(); stats_.markEventGap();
    persist();
    client_->stop();
}
void StatsController::setOutputHealth(double kbps, double fps, double droppedPercent)
{
    view_.outputKbps = kbps;
    view_.outputFps = fps;
    view_.droppedPercent = droppedPercent;
}

void StatsController::streamResult(const QJsonObject &stream, qint64 fetchedAtMs)
{
    if (stopped_ || !view_.authenticated) return;
    view_.checkedAtMs = fetchedAtMs;
    if (boundaryPending_) {
        const auto resultId = stream["id"].toString();
        const bool awaitingOnline = !expectedStreamId_.isEmpty() && resultId != expectedStreamId_;
        const bool previousStillListed = expectedStreamId_.isEmpty() && !stream.isEmpty() &&
            resultId.toStdString() == stats_.state().streamId;
        if (awaitingOnline || previousStillListed) {
            view_.stale = true;
            view_.status = "Waiting for Twitch to confirm the stream change";
            render();
            return;
        }
    }
    if (stream.isEmpty()) {
        if (stats_.state().hasSession && stats_.state().live && ++emptyResults_ < 2) {
            stats_.markViewerGap();
            view_.stale = true;
            view_.status = "Confirming Twitch live status";
            render();
            return;
        }
        stats_.finish(fetchedAtMs);
        view_.live = false;
        view_.stale = false;
        view_.viewers.reset();
        view_.status = "Offline";
        boundaryPending_ = false;
        boundaryDiscardedEvents_ = false;
        expectedStreamId_.clear();
        persist();
        render();
        return;
    }
    emptyResults_ = 0;
    const auto id = stream["id"].toString();
    const auto start = timestamp(stream["started_at"].toString());
    const auto rawCount = stream["viewer_count"];
    if (id.isEmpty() || stream["user_id"].toString() != broadcasterId_ ||
        start <= 0 || start > fetchedAtMs || !rawCount.isDouble() ||
        rawCount.toDouble() < 0 || rawCount.toDouble() > std::numeric_limits<int>::max() ||
        std::floor(rawCount.toDouble()) != rawCount.toDouble()) {
        stats_.markViewerGap();
        view_.stale = true;
        view_.status = "Twitch returned incomplete stream data";
        render();
        return;
    }
    if (stats_.state().streamId != id.toStdString() || stats_.state().broadcasterId != broadcasterId_.toStdString()) {
        if (stats_.state().hasSession) {
            stats_.finish(fetchedAtMs);
            persist();
        }
        stats_ = SessionStats{};
        QString error;
        store_.load(broadcasterId_, id, stats_, &error);
        activity_.clear();
        if (!error.isEmpty()) activity_.append(error);
    }
    if (!stats_.beginSession(broadcasterId_.toStdString(), id.toStdString(), start, fetchedAtMs) ||
        !stats_.sample(rawCount.toInt(), fetchedAtMs)) {
        view_.stale = true;
        view_.status = "Stream observation could not be recorded";
        render();
        return;
    }
    if (!view_.eventsConnected || !failedTypes_.isEmpty()) stats_.markEventGap();
    if (boundaryDiscardedEvents_) stats_.markEventGap();
    boundaryPending_ = false;
    boundaryDiscardedEvents_ = false;
    expectedStreamId_.clear();
    view_.live = true;
    view_.stale = false;
    view_.viewers = rawCount.toInt();
    view_.startedAtMs = start;
    view_.title = stream["title"].toString();
    view_.category = stream["game_name"].toString();
    view_.status = "Live on Twitch";
    dirty_ = true;
    persist();
    render();
}

void StatsController::processEvent(const QString &id, const QString &type, const QJsonObject &json, qint64 atMs)
{
    if (stopped_ || !view_.authenticated) return;
    if (type == "stream.online" || type == "stream.offline") {
        boundaryPending_ = true;
        expectedStreamId_ = type == "stream.online" ? json["id"].toString() : QString{};
        stats_.markViewerGap();
        stats_.markEventGap();
        view_.stale = true;
        view_.status = "Confirming Twitch stream change";
        dirty_ = true;
        client_->requestStream();
        return;
    }
    // EventSub has no stream ID on these activity events. Do not assign an
    // ambiguous boundary event to the wrong broadcast while Helix catches up.
    if (boundaryPending_) {
        boundaryDiscardedEvents_ = true;
        stats_.markEventGap();
        dirty_ = true;
        return;
    }
    if (!stats_.state().hasSession) return;
    Event e;
    e.id = id.toStdString();
    e.atMs = atMs;
    e.actorId = json["user_id"].toString().toStdString();
    QString label;
    const auto user = json["user_name"].toString("Anonymous");
    if (type == "channel.follow") {
        e.type = EventType::Follow;
        const auto followed = timestamp(json["followed_at"].toString());
        if (followed > 0) e.atMs = followed;
        label = user + " followed";
    } else if (type == "channel.subscribe") {
        e.type = EventType::Subscription;
        e.isGift = json["is_gift"].toBool();
        e.isTrial = json["is_free_trial"].toBool();
        if (!e.isGift) label = user + (e.isTrial ? " started a trial" : " — subscription event");
    } else if (type == "channel.subscription.gift") {
        e.type = EventType::Gift;
        e.amount = json["total"].toInteger(-1);
        label = user + " gifted " + QString::number(e.amount);
    } else if (type == "channel.subscription.message") {
        e.type = EventType::Resub;
        label = user + " shared a resub notice";
    } else if (type == "channel.cheer") {
        e.type = EventType::Cheer;
        e.amount = json["bits"].toInteger(-1);
        label = user + " cheered " + QString::number(e.amount) + " bits";
    } else if (type == "channel.raid") {
        if (json["to_broadcaster_user_id"].toString() != broadcasterId_) return;
        e.type = EventType::Raid;
        e.amount = json["viewers"].toInteger(-1);
        label = json["from_broadcaster_user_name"].toString() + " raided with " + QString::number(e.amount);
    } else if (type == "channel.chat.message") {
        e.type = EventType::Chat;
        e.actorId = json["chatter_user_id"].toString().toStdString();
        e.sourceBroadcasterId = json["source_broadcaster_user_id"].toString().toStdString();
    } else {
        return;
    }
    // A badly skewed client clock or malformed delivery must not create an invented future event.
    if (e.atMs <= 0 || e.atMs > nowMs() + 60000) return;
    if (!stats_.event(e)) return;
    if (!label.isEmpty()) {
        activity_.prepend(QDateTime::fromMSecsSinceEpoch(e.atMs).toLocalTime().toString("HH:mm") + "  " + label);
        while (activity_.size() > 25) activity_.removeLast();
    }
    dirty_ = true;
    if (e.type != EventType::Chat) persist();
}

bool StatsController::hasType(const QString &type) const
{
    return eventTypes_.contains(type) && !failedTypes_.contains(type);
}

void StatsController::render()
{
    if (!dock_) return;
    const auto &s = stats_.state();
    if (view_.authenticated && s.hasSession) {
        view_.average = stats_.average();
        view_.peak = stats_.peak();
        view_.viewerHistory.clear();
        for (const auto &p : s.viewerSamples) {
            if (p.breakBefore && !view_.viewerHistory.isEmpty())
                view_.viewerHistory.append(QPointF(double(p.atMs), std::numeric_limits<double>::quiet_NaN()));
            view_.viewerHistory.append(QPointF(double(p.atMs), p.viewers));
        }
        const auto end = s.live ? nowMs() : s.finishedAtMs;
        const auto elapsed = std::max<qint64>(0, end - s.startedAtMs);
        const double coverage = elapsed > 0 ? 100.0 * double(s.observedViewerMs) / double(elapsed) : 0;
        view_.coverage = QString("Tracking since %1 · %2% viewer coverage")
                             .arg(QDateTime::fromMSecsSinceEpoch(s.observedAtMs).toLocalTime().toString("HH:mm"))
                             .arg(std::clamp(coverage, 0.0, 100.0), 0, 'f', 0);
        if (s.hasEventGaps || s.observedAtMs > s.startedAtMs + 15000)
            view_.coverage += " · Events partial";
        if (sessionSaveFailed_) view_.coverage += " · Session not saved";
        if (!storageWarning_.isEmpty()) view_.coverage += " · Sign-in not saved";
        if (s.eventLimitReached) view_.eventStatus = "Activity limit reached; event tracking paused for this session";
        const bool canCount = !s.eventLimitReached;
        view_.follows = canCount && hasType("channel.follow") ? count(s.follows) : -1;
        view_.subscriptionEvents = canCount && hasType("channel.subscribe") ? count(s.subscriptionStarts) : -1;
        view_.gifts = canCount && hasType("channel.subscription.gift") ? count(s.giftedSubscriptions) : -1;
        view_.resubNotices = canCount && hasType("channel.subscription.message") ? count(s.resubMessages) : -1;
        view_.bits = canCount && hasType("channel.cheer") ? count(s.bitsCheered) : -1;
        view_.raids = canCount && hasType("channel.raid") ? count(s.raids) : -1;
        view_.activeChatters = canCount && hasType("channel.chat.message") ? qint64(stats_.activeChatters(nowMs())) : -1;
        view_.messagesLastMinute = canCount && hasType("channel.chat.message") ? qint64(stats_.messagesLastMinute(nowMs())) : -1;
        if (view_.live && view_.checkedAtMs > 0 && nowMs() - view_.checkedAtMs > kMaxViewerIntervalMs) {
            view_.stale = true;
            view_.status = "Twitch data is stale";
        }
        view_.activity = activity_;
    }
    if (!storageWarning_.isEmpty() && !view_.eventStatus.contains(storageWarning_))
        view_.eventStatus += (view_.eventStatus.isEmpty() ? QString{} : QStringLiteral(" · ")) + storageWarning_;
    dock_->setState(view_);
}

void StatsController::persist()
{
    QString error;
    sessionSaveFailed_ = !store_.save(stats_, &error);
    dirty_ = sessionSaveFailed_;
}

void StatsController::exportCsv()
{
    if (!stats_.state().hasSession) return;
    const auto path = QFileDialog::getSaveFileName(dock_, "Export observed viewer samples",
        "twitch-viewer-samples.csv", "CSV files (*.csv)");
    if (path.isEmpty()) return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(dock_, "Export failed", file.errorString());
        return;
    }
    QByteArray bytes("fetched_at_utc,viewer_count,gap_before\n");
    for (const auto &s : stats_.state().viewerSamples)
        bytes += QDateTime::fromMSecsSinceEpoch(s.atMs).toUTC().toString(Qt::ISODateWithMs).toUtf8() +
                 ',' + QByteArray::number(s.viewers) + ',' + (s.breakBefore ? "true" : "false") + '\n';
    if (file.write(bytes) != bytes.size() || !file.commit())
        QMessageBox::warning(dock_, "Export failed", file.errorString());
}
}
