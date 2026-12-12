#pragma once

#include <QJsonObject>
#include <QString>

namespace twitchstats {

// Credentials are never part of the statistics/session files.
class CredentialStore {
public:
    static bool available();
    static QJsonObject read(const QString &clientId, QString *error = nullptr);
    static bool write(const QString &clientId, const QJsonObject &credentials,
                      QString *error = nullptr);
    static bool remove(const QString &clientId, QString *error = nullptr);
};

} // namespace twitchstats
