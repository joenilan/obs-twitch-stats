#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <memory>

namespace twitchstats {

class TwitchClient final : public QObject {
    Q_OBJECT
public:
    explicit TwitchClient(QObject *parent = nullptr);
    ~TwitchClient() override;

    void setClientId(const QString &clientId);
    QString clientId() const;
    void restoreSession();
    void beginDeviceLogin();
    void cancelDeviceLogin();
    void disconnectAccount();
    void requestStream();
    void stop();

signals:
    void authStateChanged(QString state, QString message);
    void deviceCodeReady(QString code, QUrl verificationUrl, int expiresIn);
    void accountReady(QString id, QString login, QString displayName);
    void loggedOut();
    // An empty object means a successful Twitch response says the channel is offline.
    // Errors are always emitted through requestFailed instead.
    void streamResult(QJsonObject stream, qint64 fetchedAtMs);
    void requestFailed(QString subsystem, QString message);
    void eventReceived(QString messageId, QString type, QJsonObject event,
                       qint64 timestampMs);
    void eventCoverageChanged(bool connected, QString detail);
    void capabilitiesChanged(QStringList supportedTypes, QStringList failedTypes);

private:
    struct Private;
    std::unique_ptr<Private> d;
};

} // namespace twitchstats
