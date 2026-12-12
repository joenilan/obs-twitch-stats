#pragma once

#include "session_stats.hpp"
#include <QJsonObject>
#include <QString>

namespace twitchstats {
class SessionStore {
public:
    explicit SessionStore(QString directory);
    bool save(const SessionStats &stats, QString *error = nullptr) const;
    bool load(const QString &broadcaster, const QString &stream,
              SessionStats &stats, QString *error = nullptr) const;
    static QJsonObject encode(const State &s);
    static bool decode(const QJsonObject &json, State &s);
private:
    QString pathFor(const QString &broadcaster, const QString &stream) const;
    QString directory_;
};
}
