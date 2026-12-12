#pragma once

#include "session_stats.hpp"
#include "session_store.hpp"
#include "view_state.hpp"
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <memory>

class QSettings;
namespace twitchstats {
class StatsDock;
class TwitchClient;
class StatsController : public QObject {
    Q_OBJECT
public:
    explicit StatsController(StatsDock *dock, QString dataDirectory, QObject *parent = nullptr);
    ~StatsController() override;
    void start();
    void shutdown();
    void setOutputHealth(double kbps, double fps, double droppedPercent);
private:
    void streamResult(const QJsonObject &stream, qint64 fetchedAtMs);
    void processEvent(const QString &id, const QString &type, const QJsonObject &event, qint64 atMs);
    void render();
    void persist();
    void exportCsv();
    bool hasType(const QString &type) const;
    QPointer<StatsDock> dock_;
    TwitchClient *client_ = nullptr;
    std::unique_ptr<QSettings> settings_;
    SessionStore store_;
    SessionStats stats_;
    ViewState view_;
    QTimer poll_, paint_, checkpoint_;
    QString broadcasterId_;
    QString login_;
    QSet<QString> eventTypes_;
    QSet<QString> failedTypes_;
    QStringList activity_;
    int emptyResults_ = 0;
    bool stopped_ = false;
    bool dirty_ = false;
    bool eventEverConnected_ = false;
    bool sessionSaveFailed_ = false;
    bool boundaryPending_ = false;
    bool boundaryDiscardedEvents_ = false;
    QString expectedStreamId_;
    QString storageWarning_;
};
}
