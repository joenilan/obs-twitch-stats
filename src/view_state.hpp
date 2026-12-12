#pragma once

#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

namespace twitchstats {
struct ViewState {
    bool authenticated = false;
    bool live = false;
    bool stale = false;
    bool eventsConnected = false;
    QString account;
    QString title;
    QString category;
    QString status = QStringLiteral("Connect your Twitch account");
    QString coverage = QStringLiteral("Your live session will appear here.");
    QString eventStatus;
    qint64 startedAtMs = 0;
    qint64 checkedAtMs = 0;
    std::optional<int> viewers;
    std::optional<double> average;
    std::optional<int> peak;
    qint64 follows = -1;
    qint64 subscriptionEvents = -1;
    qint64 gifts = -1;
    qint64 resubNotices = -1;
    qint64 bits = -1;
    qint64 raids = -1;
    qint64 activeChatters = -1;
    qint64 messagesLastMinute = -1;
    double outputKbps = -1;
    double outputFps = -1;
    double droppedPercent = -1;
    QVector<QPointF> viewerHistory;
    QStringList activity;
};
}
