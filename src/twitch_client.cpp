#include "twitch_client.hpp"
#include "credential_store.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUrlQuery>
#include <QWebSocket>
#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace twitchstats {
namespace {
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

const QStringList &requestedScopes()
{
    static const QStringList scopes{QStringLiteral("moderator:read:followers"),
                                    QStringLiteral("channel:read:subscriptions"),
                                    QStringLiteral("bits:read"),
                                    QStringLiteral("user:read:chat")};
    return scopes;
}

QByteArray form(const QList<QPair<QString, QString>> &fields)
{
    QByteArray encoded;
    for (const auto &field : fields) {
        if (!encoded.isEmpty())
            encoded += '&';
        // QUrlQuery deliberately leaves literal '+' intact. Form decoding
        // would interpret it as a space, corrupting some OAuth tokens.
        encoded += QUrl::toPercentEncoding(field.first);
        encoded += '=';
        encoded += QUrl::toPercentEncoding(field.second);
    }
    return encoded;
}

qint64 timestampMs(QString timestamp)
{
    // Twitch sends RFC3339 with nanoseconds; Qt only needs milliseconds here.
    timestamp.replace(QRegularExpression(QStringLiteral("\\.(\\d{3})\\d+(?=Z|[+-])")),
                      QStringLiteral(".\\1"));
    const QDateTime value = QDateTime::fromString(timestamp, Qt::ISODateWithMs);
    return value.isValid() ? value.toMSecsSinceEpoch() : 0;
}

bool isTwitchVerificationUrl(const QUrl &url)
{
    return url.scheme() == QStringLiteral("https") &&
           (url.host() == QStringLiteral("www.twitch.tv") ||
            url.host() == QStringLiteral("twitch.tv")) &&
           url.path() == QStringLiteral("/activate") && url.userInfo().isEmpty();
}

bool isTwitchReconnectUrl(const QUrl &url)
{
    return url.scheme() == QStringLiteral("wss") &&
           url.host() == QStringLiteral("eventsub.wss.twitch.tv") &&
           url.userInfo().isEmpty();
}

QStringList sorted(const QSet<QString> &values)
{
    QStringList result = values.values();
    result.sort();
    return result;
}
} // namespace

struct TwitchClient::Private final : QObject {
    struct HttpResult {
        int status = 0;
        QJsonObject json;
        bool validJson = false;
        bool networkError = false;
        qint64 retryMs = 60000;
    };
    using HttpCallback = std::function<void(HttpResult)>;
    using ReadyCallback = std::function<void(bool)>;

    TwitchClient *q;
    QNetworkAccessManager network{this};
    QTimer deviceTimer{this};
    QTimer expiryTimer{this};
    QTimer validationTimer{this};
    QTimer socketWatchdog{this};
    QTimer reconnectTimer{this};
    QString appId;
    QString accessToken;
    QString refreshToken;
    QString userId;
    QString login;
    QStringList scopes;
    qint64 tokenExpiresAt = 0;
    QString deviceCode;
    qint64 deviceExpiresAt = 0;
    int deviceIntervalMs = 5000;
    bool deviceBusy = false;
    bool deviceFlow = false;
    bool streamBusy = false;
    bool refreshing = false;
    bool running = false;
    bool authenticated = false;
    bool storageWarningShown = false;
    qint64 nextStreamAt = 0;
    quint64 generation = 0;
    std::vector<ReadyCallback> refreshWaiters;

    QPointer<QWebSocket> activeSocket;
    QPointer<QWebSocket> handoverSocket;
    QString sessionId;
    QHash<QWebSocket *, qint64> socketDeadlines;
    QHash<QWebSocket *, int> socketKeepaliveMs;
    QSet<QString> supportedTypes;
    QSet<QString> failedTypes;
    QSet<QString> pendingTypes;
    int subscriptionPending = 0;
    int reconnectAttempts = 0;
    int handoverAttempts = 0;
    bool scheduledHandover = false;
    QUrl handoverUrl;

    explicit Private(TwitchClient *owner) : q(owner)
    {
        deviceTimer.setSingleShot(true);
        expiryTimer.setSingleShot(true);
        validationTimer.setInterval(60 * 60 * 1000);
        socketWatchdog.setInterval(1000);
        reconnectTimer.setSingleShot(true);
        connect(&deviceTimer, &QTimer::timeout, this, [this] { pollDevice(); });
        connect(&expiryTimer, &QTimer::timeout, this, [this] {
            if (!deviceCode.isEmpty())
                failDevice(QStringLiteral("That code expired. Select Connect Twitch to get another."));
        });
        connect(&validationTimer, &QTimer::timeout, this, [this] {
            if (authenticated && !refreshing)
                validate(true, [this](bool ok) {
                    if (!ok && authenticated)
                        emit q->requestFailed(QStringLiteral("auth"),
                                              QStringLiteral("Twitch account validation is temporarily unavailable."));
                });
        });
        connect(&socketWatchdog, &QTimer::timeout, this, [this] { checkSockets(); });
        connect(&reconnectTimer, &QTimer::timeout, this, [this] {
            if (running && authenticated)
                openSocket(scheduledHandover ? handoverUrl
                                            : QUrl(QStringLiteral("wss://eventsub.wss.twitch.tv/ws")),
                           scheduledHandover);
        });
    }

    ~Private() override { resetNetwork(); }

    void resetNetwork()
    {
        ++generation;
        running = false;
        authenticated = false;
        deviceTimer.stop();
        expiryTimer.stop();
        validationTimer.stop();
        socketWatchdog.stop();
        reconnectTimer.stop();
        deviceCode.clear();
        deviceBusy = false;
        deviceFlow = false;
        streamBusy = false;
        refreshing = false;
        nextStreamAt = 0;
        refreshWaiters.clear();
        const auto replies = network.findChildren<QNetworkReply *>();
        for (auto *reply : replies)
            reply->abort();
        const auto sockets = findChildren<QWebSocket *>();
        activeSocket = nullptr;
        handoverSocket = nullptr;
        for (auto *socket : sockets) {
            socket->abort();
            socket->deleteLater();
        }
        socketDeadlines.clear();
        socketKeepaliveMs.clear();
        sessionId.clear();
        supportedTypes.clear();
        failedTypes.clear();
        pendingTypes.clear();
        subscriptionPending = 0;
        reconnectAttempts = 0;
        handoverAttempts = 0;
        handoverUrl.clear();
    }

    void clearTokens()
    {
        accessToken.clear();
        refreshToken.clear();
        userId.clear();
        login.clear();
        scopes.clear();
        tokenExpiresAt = 0;
    }

    void disconnectAccount(const QString &message)
    {
        resetNetwork();
        clearTokens();
        QString error;
        CredentialStore::remove(appId, &error);
        emit q->capabilitiesChanged({}, {});
        emit q->eventCoverageChanged(false, QStringLiteral("Twitch disconnected"));
        emit q->loggedOut();
        emit q->authStateChanged(QStringLiteral("disconnected"), message);
        if (!error.isEmpty())
            emit q->requestFailed(QStringLiteral("storage"), error);
    }

    void requireLogin(const QString &reason)
    {
        disconnectAccount(reason);
        emit q->authStateChanged(QStringLiteral("authorization_required"), reason);
        emit q->requestFailed(QStringLiteral("auth"), reason);
    }

    void http(const QByteArray &method, const QUrl &url, const QByteArray &body,
              const QByteArray &contentType, const QByteArray &authorization,
              bool useClientId, HttpCallback callback)
    {
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
        request.setRawHeader("Accept", "application/json");
        request.setRawHeader("User-Agent", "OBS-Twitch-Stats/0.1");
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::ManualRedirectPolicy);
        request.setTransferTimeout(10000);
        if (!authorization.isEmpty())
            request.setRawHeader("Authorization", authorization);
        if (useClientId)
            request.setRawHeader("Client-Id", appId.toUtf8());
        QNetworkReply *reply = method == "GET" ? network.get(request)
                                               : network.sendCustomRequest(request, method, body);
        const quint64 epoch = generation;
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, epoch, callback = std::move(callback)]() mutable {
            if (epoch != generation || !running) {
                reply->deleteLater();
                return;
            }
            HttpResult result;
            result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            result.networkError = reply->error() != QNetworkReply::NoError && result.status == 0;
            QJsonParseError error;
            const QJsonDocument document = QJsonDocument::fromJson(reply->readAll(), &error);
            result.validJson = error.error == QJsonParseError::NoError && document.isObject();
            if (result.validJson)
                result.json = document.object();
            bool secondsOk = false;
            const QByteArray retryHeader = reply->rawHeader("Retry-After");
            const qint64 seconds = retryHeader.toLongLong(&secondsOk);
            if (secondsOk) {
                result.retryMs = std::max<qint64>(1000, seconds * 1000);
            } else {
                const QDateTime retryDate = QDateTime::fromString(QString::fromLatin1(retryHeader),
                                                                 Qt::RFC2822Date);
                bool resetOk = false;
                const qint64 reset = reply->rawHeader("Ratelimit-Reset").toLongLong(&resetOk);
                if (retryDate.isValid())
                    result.retryMs = std::max<qint64>(1000, retryDate.toMSecsSinceEpoch() - nowMs());
                else if (resetOk)
                    result.retryMs = std::max<qint64>(1000, reset * 1000 - nowMs());
            }
            reply->deleteLater();
            callback(std::move(result));
        });
    }

    void saveTokens()
    {
        QJsonArray scopeArray;
        for (const QString &scope : scopes)
            scopeArray.append(scope);
        const QJsonObject credentials{{QStringLiteral("access_token"), accessToken},
                                      {QStringLiteral("refresh_token"), refreshToken},
                                      {QStringLiteral("user_id"), userId},
                                      {QStringLiteral("scopes"), scopeArray}};
        QString error;
        if (!CredentialStore::write(appId, credentials, &error) && !storageWarningShown) {
            storageWarningShown = true;
            emit q->requestFailed(QStringLiteral("storage"), error);
        }
    }

    bool installTokens(const QJsonObject &object)
    {
        const QString access = object.value(QStringLiteral("access_token")).toString();
        const QString refresh = object.value(QStringLiteral("refresh_token")).toString();
        if (access.isEmpty() || refresh.isEmpty())
            return false;
        accessToken = access;
        refreshToken = refresh;
        tokenExpiresAt = nowMs() + qint64(object.value(QStringLiteral("expires_in")).toInt()) * 1000;
        scopes.clear();
        for (const QJsonValue &scope : object.value(QStringLiteral("scope")).toArray())
            scopes.append(scope.toString());
        // Public device-flow refresh tokens rotate. Save the new pair together
        // before any subsequent request; never refresh using the old pair again.
        saveTokens();
        return true;
    }

    void validate(bool mayRefresh, ReadyCallback callback, int rateRetries = 0)
    {
        if (accessToken.isEmpty()) {
            if (mayRefresh && !refreshToken.isEmpty())
                refresh(std::move(callback));
            else
                callback(false);
            return;
        }
        const QString usedToken = accessToken;
        http("GET", QUrl(QStringLiteral("https://id.twitch.tv/oauth2/validate")), {},
             "application/json", QByteArray("OAuth ") + usedToken.toUtf8(), false,
             [this, mayRefresh, usedToken, callback = std::move(callback), rateRetries](HttpResult response) mutable {
            if (usedToken != accessToken) {
                validate(false, std::move(callback));
                return;
            }
            if (response.status == 401) {
                if (mayRefresh && !refreshToken.isEmpty()) {
                    refresh(std::move(callback));
                } else {
                    callback(false);
                    requireLogin(QStringLiteral("Your Twitch connection expired. Connect Twitch again."));
                }
                return;
            }
            if (response.status == 429 && rateRetries < 1) {
                const quint64 epoch = generation;
                QTimer::singleShot(static_cast<int>(std::min<qint64>(response.retryMs, 2147483647)), this,
                                   [this, epoch, mayRefresh, callback = std::move(callback), rateRetries]() mutable {
                    if (epoch == generation && running)
                        validate(mayRefresh, std::move(callback), rateRetries + 1);
                });
                return;
            }
            if (response.status != 200 || !response.validJson) {
                callback(false);
                if (!authenticated)
                    emit q->authStateChanged(QStringLiteral("connection_error"),
                        QStringLiteral("Twitch sign-in could not be verified. Check your connection and try again."));
                emit q->requestFailed(QStringLiteral("auth"),
                                      QStringLiteral("Could not verify the Twitch connection. Check your internet connection and try again."));
                return;
            }
            const QString returnedClient = response.json.value(QStringLiteral("client_id")).toString();
            const QString returnedUser = response.json.value(QStringLiteral("user_id")).toString();
            if (returnedClient != appId || returnedUser.isEmpty() ||
                (!userId.isEmpty() && returnedUser != userId)) {
                callback(false);
                requireLogin(QStringLiteral("The saved Twitch authorization does not match this app or account. Connect again."));
                return;
            }
            userId = returnedUser;
            login = response.json.value(QStringLiteral("login")).toString();
            scopes.clear();
            for (const QJsonValue &scope : response.json.value(QStringLiteral("scopes")).toArray())
                scopes.append(scope.toString());
            tokenExpiresAt = nowMs() + qint64(response.json.value(QStringLiteral("expires_in")).toInt()) * 1000;
            saveTokens();
            callback(true);
        });
    }

    void finishRefresh(bool success)
    {
        refreshing = false;
        auto waiters = std::move(refreshWaiters);
        refreshWaiters.clear();
        for (auto &waiter : waiters)
            waiter(success);
    }

    void refresh(ReadyCallback callback)
    {
        refreshWaiters.push_back(std::move(callback));
        if (refreshing)
            return;
        if (refreshToken.isEmpty()) {
            finishRefresh(false);
            requireLogin(QStringLiteral("Connect Twitch again to continue."));
            return;
        }
        refreshing = true;
        refreshRequest(0);
    }

    void refreshRequest(int rateRetries)
    {
        const QByteArray body = form({{QStringLiteral("client_id"), appId},
                                      {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
                                      {QStringLiteral("refresh_token"), refreshToken}});
        http("POST", QUrl(QStringLiteral("https://id.twitch.tv/oauth2/token")), body,
             "application/x-www-form-urlencoded", {}, false,
             [this, rateRetries](HttpResult response) {
            if (response.status == 429 && rateRetries < 1) {
                const quint64 epoch = generation;
                QTimer::singleShot(static_cast<int>(std::min<qint64>(response.retryMs, 2147483647)), this,
                                   [this, epoch, rateRetries] {
                    if (epoch == generation && running)
                        refreshRequest(rateRetries + 1);
                });
                return;
            }
            if (response.status == 400 || response.status == 401) {
                finishRefresh(false);
                requireLogin(QStringLiteral("Twitch needs you to connect again. Your saved authorization is no longer valid."));
                return;
            }
            if (response.status != 200 || !response.validJson || !installTokens(response.json)) {
                finishRefresh(false);
                emit q->requestFailed(QStringLiteral("auth"),
                                      QStringLiteral("Twitch token refresh failed. The dock will retry when it next checks your stream."));
                return;
            }
            validate(false, [this](bool valid) { finishRefresh(valid); });
        });
    }

    void authenticationReady()
    {
        authenticated = true;
        deviceFlow = false;
        deviceTimer.stop();
        expiryTimer.stop();
        deviceCode.clear();
        validationTimer.start();
        emit q->authStateChanged(QStringLiteral("connected"),
                                 QStringLiteral("Connected as %1").arg(login));
        emit q->accountReady(userId, login, login);
        openSocket(QUrl(QStringLiteral("wss://eventsub.wss.twitch.tv/ws")), false);
    }

    void restore()
    {
        resetNetwork();
        clearTokens();
        if (appId.isEmpty()) {
            emit q->authStateChanged(QStringLiteral("configuration_required"),
                                     QStringLiteral("This development build needs a registered Twitch app client ID."));
            return;
        }
        QString error;
        const QJsonObject saved = CredentialStore::read(appId, &error);
        if (!error.isEmpty())
            emit q->requestFailed(QStringLiteral("storage"), error);
        accessToken = saved.value(QStringLiteral("access_token")).toString();
        refreshToken = saved.value(QStringLiteral("refresh_token")).toString();
        userId = saved.value(QStringLiteral("user_id")).toString();
        if (accessToken.isEmpty() && refreshToken.isEmpty()) {
            emit q->authStateChanged(QStringLiteral("disconnected"), QStringLiteral("Connect your Twitch account"));
            return;
        }
        running = true;
        emit q->authStateChanged(QStringLiteral("connecting"), QStringLiteral("Checking your saved Twitch connection…"));
        validate(true, [this](bool valid) {
            if (valid)
                authenticationReady();
        });
    }

    void beginDevice()
    {
        if (appId.isEmpty()) {
            emit q->authStateChanged(QStringLiteral("configuration_required"),
                                     QStringLiteral("Set the registered Twitch app client ID before connecting."));
            return;
        }
        disconnectAccount(QStringLiteral("Starting Twitch sign-in…"));
        running = true;
        deviceFlow = true;
        storageWarningShown = false;
        emit q->authStateChanged(QStringLiteral("connecting"), QStringLiteral("Requesting a Twitch activation code…"));
        requestDeviceCode(0);
    }

    void requestDeviceCode(int rateRetries)
    {
        http("POST", QUrl(QStringLiteral("https://id.twitch.tv/oauth2/device")),
             form({{QStringLiteral("client_id"), appId},
                   {QStringLiteral("scopes"), requestedScopes().join(QLatin1Char(' '))}}),
             "application/x-www-form-urlencoded", {}, false,
             [this, rateRetries](HttpResult response) {
            if (response.status == 429 && rateRetries < 1) {
                emit q->authStateChanged(QStringLiteral("connecting"),
                                         QStringLiteral("Twitch asked the dock to wait before requesting a code."));
                const quint64 epoch = generation;
                QTimer::singleShot(static_cast<int>(std::min<qint64>(response.retryMs, 2147483647)), this,
                                   [this, epoch, rateRetries] {
                    if (epoch == generation && running)
                        requestDeviceCode(rateRetries + 1);
                });
                return;
            }
            const QUrl uri(response.json.value(QStringLiteral("verification_uri")).toString());
            const QString code = response.json.value(QStringLiteral("user_code")).toString();
            const QString device = response.json.value(QStringLiteral("device_code")).toString();
            const int expires = response.json.value(QStringLiteral("expires_in")).toInt();
            if (response.status != 200 || !response.validJson || code.isEmpty() ||
                device.isEmpty() || expires <= 0 || !isTwitchVerificationUrl(uri)) {
                failDevice(QStringLiteral("Twitch could not provide an activation code. Check the app client ID and try again."));
                return;
            }
            deviceCode = device;
            deviceExpiresAt = nowMs() + qint64(expires) * 1000;
            deviceIntervalMs = std::max(5, response.json.value(QStringLiteral("interval")).toInt(5)) * 1000;
            expiryTimer.start(static_cast<int>(std::min<qint64>(qint64(expires) * 1000, 2147483647)));
            emit q->deviceCodeReady(code, uri, expires);
            emit q->authStateChanged(QStringLiteral("awaiting_authorization"),
                                     QStringLiteral("Enter the code on Twitch and approve the requested permissions."));
            deviceTimer.start(deviceIntervalMs);
        });
    }

    void failDevice(const QString &message)
    {
        resetNetwork();
        clearTokens();
        emit q->authStateChanged(QStringLiteral("disconnected"), message);
        emit q->requestFailed(QStringLiteral("auth"), message);
    }

    void pollDevice()
    {
        if (deviceBusy || deviceCode.isEmpty() || !running)
            return;
        if (nowMs() >= deviceExpiresAt) {
            failDevice(QStringLiteral("That Twitch code expired. Select Connect Twitch to get another."));
            return;
        }
        deviceBusy = true;
        http("POST", QUrl(QStringLiteral("https://id.twitch.tv/oauth2/token")),
             form({{QStringLiteral("client_id"), appId},
                   {QStringLiteral("scopes"), requestedScopes().join(QLatin1Char(' '))},
                   {QStringLiteral("device_code"), deviceCode},
                   {QStringLiteral("grant_type"), QStringLiteral("urn:ietf:params:oauth:grant-type:device_code")}}),
             "application/x-www-form-urlencoded", {}, false,
             [this](HttpResult response) {
            deviceBusy = false;
            if (response.status == 200 && response.validJson && installTokens(response.json)) {
                deviceTimer.stop();
                expiryTimer.stop();
                deviceCode.clear();
                validate(false, [this](bool valid) {
                    if (valid)
                        authenticationReady();
                });
                return;
            }
            QString reason = response.json.value(QStringLiteral("error")).toString();
            if (reason.isEmpty())
                reason = response.json.value(QStringLiteral("message")).toString();
            if (reason == QStringLiteral("authorization_pending")) {
                deviceTimer.start(deviceIntervalMs);
            } else if (reason == QStringLiteral("slow_down")) {
                deviceIntervalMs += 5000;
                deviceTimer.start(deviceIntervalMs);
            } else if (response.status == 429) {
                deviceTimer.start(static_cast<int>(std::min<qint64>(
                    std::max<qint64>(deviceIntervalMs, response.retryMs), 2147483647)));
            } else if (response.networkError || response.status >= 500) {
                deviceTimer.start(std::max(deviceIntervalMs, 10000));
            } else if (reason == QStringLiteral("access_denied")) {
                failDevice(QStringLiteral("Twitch authorization was declined."));
            } else if (reason == QStringLiteral("expired_token") ||
                       reason == QStringLiteral("invalid device code")) {
                failDevice(QStringLiteral("That Twitch code is no longer valid. Connect again for a new code."));
            } else {
                failDevice(QStringLiteral("Twitch sign-in did not complete. Select Connect Twitch to try again."));
            }
        });
    }

    void api(const QByteArray &method, const QString &path, const QUrlQuery &query,
             const QJsonObject &body, HttpCallback callback, int authRetries = 0, int rateRetries = 0)
    {
        QUrl url(QStringLiteral("https://api.twitch.tv/helix/") + path);
        url.setQuery(query);
        const QString usedToken = accessToken;
        http(method, url, body.isEmpty() ? QByteArray{} : QJsonDocument(body).toJson(QJsonDocument::Compact),
             "application/json", QByteArray("Bearer ") + usedToken.toUtf8(), true,
             [this, method, path, query, body, callback = std::move(callback),
              usedToken, authRetries, rateRetries](HttpResult response) mutable {
            if (response.status == 401 && authRetries < 1) {
                auto retry = [this, method, path, query, body, callback = std::move(callback),
                              authRetries, rateRetries](bool ok) mutable {
                    if (ok)
                        api(method, path, query, body, std::move(callback), authRetries + 1, rateRetries);
                    else {
                        HttpResult error;
                        error.status = 401;
                        callback(std::move(error));
                    }
                };
                if (usedToken != accessToken)
                    retry(true);
                else
                    refresh(std::move(retry));
                return;
            }
            if (response.status == 429 && rateRetries < 1) {
                const quint64 epoch = generation;
                QTimer::singleShot(static_cast<int>(std::min<qint64>(response.retryMs, 2147483647)), this,
                                   [this, epoch, method, path, query, body,
                                    callback = std::move(callback), authRetries, rateRetries]() mutable {
                    if (epoch == generation && running)
                        api(method, path, query, body, std::move(callback), authRetries, rateRetries + 1);
                });
                return;
            }
            callback(std::move(response));
        });
    }

    void fetchStream()
    {
        if (!running || !authenticated || streamBusy || nowMs() < nextStreamAt)
            return;
        streamBusy = true;
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("user_id"), userId);
        api("GET", QStringLiteral("streams"), query, {}, [this](HttpResult response) {
            streamBusy = false;
            if (response.status != 200 || !response.validJson ||
                !response.json.value(QStringLiteral("data")).isArray()) {
                if (response.status == 429)
                    nextStreamAt = nowMs() + response.retryMs;
                emit q->requestFailed(QStringLiteral("stream"), response.status == 429
                    ? QStringLiteral("Twitch rate limit reached. Waiting before the next check.")
                    : QStringLiteral("Could not check your stream. Showing the last received stats."));
                return;
            }
            const QJsonArray streams = response.json.value(QStringLiteral("data")).toArray();
            if (streams.isEmpty()) {
                emit q->streamResult({}, nowMs());
                return;
            }
            const QJsonObject stream = streams.first().toObject();
            if (stream.value(QStringLiteral("user_id")).toString() != userId ||
                stream.value(QStringLiteral("id")).toString().isEmpty() ||
                !stream.value(QStringLiteral("viewer_count")).isDouble() ||
                stream.value(QStringLiteral("viewer_count")).toDouble() < 0 ||
                timestampMs(stream.value(QStringLiteral("started_at")).toString()) == 0) {
                emit q->requestFailed(QStringLiteral("stream"),
                                      QStringLiteral("Twitch returned incomplete stream data. Keeping the last valid stats."));
                return;
            }
            emit q->streamResult(stream, nowMs());
        });
    }

    void publishCapabilities()
    {
        emit q->capabilitiesChanged(sorted(supportedTypes), sorted(failedTypes));
    }

    void announceEventConnection()
    {
        if (!activeSocket || sessionId.isEmpty() || subscriptionPending != 0)
            return;
        const bool usable = !supportedTypes.isEmpty();
        emit q->eventCoverageChanged(usable, !usable
            ? QStringLiteral("Event subscriptions are unavailable; reconnect Twitch to check permissions.")
            : failedTypes.isEmpty() ? QStringLiteral("Events connected")
                                   : QStringLiteral("Events connected; some metrics need permission or are unavailable."));
    }

    void subscribeEvents(QWebSocket *socket)
    {
        struct Subscription { QString type; QString version; QString scope; QJsonObject condition; };
        const QJsonObject broadcaster{{QStringLiteral("broadcaster_user_id"), userId}};
        const QList<Subscription> requested{
            {QStringLiteral("stream.online"), QStringLiteral("1"), {}, broadcaster},
            {QStringLiteral("stream.offline"), QStringLiteral("1"), {}, broadcaster},
            {QStringLiteral("channel.raid"), QStringLiteral("1"), {},
             {{QStringLiteral("to_broadcaster_user_id"), userId}}},
            {QStringLiteral("channel.follow"), QStringLiteral("2"), QStringLiteral("moderator:read:followers"),
             {{QStringLiteral("broadcaster_user_id"), userId}, {QStringLiteral("moderator_user_id"), userId}}},
            {QStringLiteral("channel.subscribe"), QStringLiteral("1"), QStringLiteral("channel:read:subscriptions"), broadcaster},
            {QStringLiteral("channel.subscription.gift"), QStringLiteral("1"), QStringLiteral("channel:read:subscriptions"), broadcaster},
            {QStringLiteral("channel.subscription.message"), QStringLiteral("1"), QStringLiteral("channel:read:subscriptions"), broadcaster},
            {QStringLiteral("channel.cheer"), QStringLiteral("1"), QStringLiteral("bits:read"), broadcaster},
            {QStringLiteral("channel.chat.message"), QStringLiteral("1"), QStringLiteral("user:read:chat"),
             {{QStringLiteral("broadcaster_user_id"), userId}, {QStringLiteral("user_id"), userId}}},
        };
        supportedTypes.clear();
        failedTypes.clear();
        pendingTypes.clear();
        subscriptionPending = 0;
        for (const auto &subscription : requested) {
            if (!subscription.scope.isEmpty() && !scopes.contains(subscription.scope))
                failedTypes.insert(subscription.type);
            else {
                pendingTypes.insert(subscription.type);
                ++subscriptionPending;
            }
        }
        publishCapabilities();
        const QString expectedSession = sessionId;
        for (const auto &subscription : requested) {
            if (failedTypes.contains(subscription.type))
                continue;
            const QJsonObject request{{QStringLiteral("type"), subscription.type},
                                       {QStringLiteral("version"), subscription.version},
                                       {QStringLiteral("condition"), subscription.condition},
                                       {QStringLiteral("transport"),
                                        QJsonObject{{QStringLiteral("method"), QStringLiteral("websocket")},
                                                    {QStringLiteral("session_id"), sessionId}}}};
            api("POST", QStringLiteral("eventsub/subscriptions"), {}, request,
                [this, socket, expectedSession, type = subscription.type](HttpResult response) {
                if (activeSocket != socket || sessionId != expectedSession)
                    return;
                --subscriptionPending;
                pendingTypes.remove(type);
                if (response.status == 202 && response.validJson &&
                    !response.json.value(QStringLiteral("data")).toArray().isEmpty()) {
                    supportedTypes.insert(type);
                } else {
                    failedTypes.insert(type);
                    emit q->requestFailed(QStringLiteral("events"),
                                          QStringLiteral("Twitch did not enable %1; this metric is unavailable.").arg(type));
                }
                publishCapabilities();
                announceEventConnection();
            });
        }
        announceEventConnection();
    }

    void scheduleReconnect(bool handover)
    {
        if (!running || !authenticated || reconnectTimer.isActive())
            return;
        scheduledHandover = handover;
        int delay;
        if (handover) {
            if (++handoverAttempts > 3) {
                emit q->requestFailed(QStringLiteral("events"),
                                      QStringLiteral("Twitch connection handover failed. Waiting for the active connection."));
                return;
            }
            delay = 1000;
        } else {
            delay = std::min(30000, 1000 * (1 << std::min(reconnectAttempts++, 5))) +
                    int(QRandomGenerator::global()->bounded(500u));
        }
        reconnectTimer.start(delay);
    }

    void socketLost(QWebSocket *socket)
    {
        socketDeadlines.remove(socket);
        socketKeepaliveMs.remove(socket);
        if (handoverSocket == socket) {
            handoverSocket = nullptr;
            if (activeSocket)
                scheduleReconnect(true);
        } else if (activeSocket == socket) {
            activeSocket = nullptr;
            sessionId.clear();
            if (handoverSocket) {
                QPointer<QWebSocket> candidate = handoverSocket;
                handoverSocket = nullptr;
                candidate->abort();
                candidate->deleteLater();
            }
            reconnectTimer.stop();
            emit q->eventCoverageChanged(false,
                QStringLiteral("Events disconnected. Reconnecting; events missed during this gap cannot be recovered."));
            scheduleReconnect(false);
        }
        socket->deleteLater();
    }

    void checkSockets()
    {
        const auto sockets = socketDeadlines.keys();
        for (auto *socket : sockets) {
            if (nowMs() > socketDeadlines.value(socket)) {
                socketDeadlines.remove(socket);
                socket->abort();
                socketLost(socket);
            }
        }
    }

    void openSocket(const QUrl &url, bool handover)
    {
        if (!running || !authenticated || (handover && handoverSocket))
            return;
        if (!isTwitchReconnectUrl(url)) {
            emit q->requestFailed(QStringLiteral("events"), QStringLiteral("Twitch returned an invalid event connection address."));
            return;
        }
        auto *socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
        const quint64 epoch = generation;
        if (handover) {
            handoverSocket = socket;
        } else {
            if (activeSocket) {
                socket->deleteLater();
                return;
            }
            activeSocket = socket;
            emit q->eventCoverageChanged(false, QStringLiteral("Connecting to Twitch events…"));
        }
        socketDeadlines.insert(socket, nowMs() + 15000);
        socketKeepaliveMs.insert(socket, 15000);
        connect(socket, &QWebSocket::textMessageReceived, this,
                [this, socket, epoch](const QString &message) {
            if (epoch != generation || !running ||
                (activeSocket != socket && handoverSocket != socket))
                return;
            receiveSocketMessage(socket, message);
        });
        connect(socket, &QWebSocket::disconnected, this, [this, socket, epoch] {
            if (epoch == generation && running)
                socketLost(socket);
        });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        connect(socket, &QWebSocket::errorOccurred, this, [this, socket, epoch](QAbstractSocket::SocketError) {
#else
        connect(socket, qOverload<QAbstractSocket::SocketError>(&QWebSocket::error), this,
                [this, socket, epoch](QAbstractSocket::SocketError) {
#endif
            if (epoch == generation && running && socket->state() == QAbstractSocket::UnconnectedState)
                socketLost(socket);
        });
        socket->open(url);
        socketWatchdog.start();
    }

    void receiveSocketMessage(QWebSocket *socket, const QString &text)
    {
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) {
            emit q->eventCoverageChanged(false, QStringLiteral("A Twitch event could not be read; observed event totals may be incomplete."));
            return;
        }
        const QJsonObject object = document.object();
        const QJsonObject metadata = object.value(QStringLiteral("metadata")).toObject();
        const QJsonObject payload = object.value(QStringLiteral("payload")).toObject();
        const QString type = metadata.value(QStringLiteral("message_type")).toString();
        socketDeadlines[socket] = nowMs() + socketKeepaliveMs.value(socket, 15000);
        if (type == QStringLiteral("session_welcome")) {
            const QJsonObject session = payload.value(QStringLiteral("session")).toObject();
            const QString id = session.value(QStringLiteral("id")).toString();
            if (id.isEmpty()) {
                socket->abort();
                socketLost(socket);
                return;
            }
            const int keepalive = std::max(10, session.value(QStringLiteral("keepalive_timeout_seconds")).toInt(10));
            socketKeepaliveMs[socket] = keepalive * 1000 + 2000;
            socketDeadlines[socket] = nowMs() + socketKeepaliveMs.value(socket);
            reconnectAttempts = 0;
            if (handoverSocket == socket) {
                QPointer<QWebSocket> previous = activeSocket;
                activeSocket = socket;
                handoverSocket = nullptr;
                sessionId = id;
                handoverAttempts = 0;
                handoverUrl.clear();
                // If Twitch moves the socket while initial subscribe requests
                // are still in flight, their outcome is uncertain. Preserve
                // confirmed subscriptions and mark the rest unavailable.
                if (!pendingTypes.isEmpty()) {
                    failedTypes.unite(pendingTypes);
                    pendingTypes.clear();
                    subscriptionPending = 0;
                    publishCapabilities();
                }
                if (previous) {
                    socketDeadlines.remove(previous);
                    socketKeepaliveMs.remove(previous);
                    previous->close();
                    previous->deleteLater();
                }
                // Twitch transfers subscriptions to the new session. Creating
                // them again here would produce duplicates/conflicts.
                announceEventConnection();
            } else {
                sessionId = id;
                subscribeEvents(socket);
            }
        } else if (type == QStringLiteral("session_reconnect")) {
            const QUrl reconnect(payload.value(QStringLiteral("session")).toObject()
                                     .value(QStringLiteral("reconnect_url")).toString());
            if (!isTwitchReconnectUrl(reconnect)) {
                emit q->requestFailed(QStringLiteral("events"), QStringLiteral("Twitch returned an invalid reconnection address."));
                return;
            }
            handoverUrl = reconnect;
            handoverAttempts = 0;
            openSocket(reconnect, true);
        } else if (type == QStringLiteral("notification")) {
            const QString messageId = metadata.value(QStringLiteral("message_id")).toString();
            const QString eventType = payload.value(QStringLiteral("subscription")).toObject()
                                          .value(QStringLiteral("type")).toString();
            const qint64 at = timestampMs(metadata.value(QStringLiteral("message_timestamp")).toString());
            const QJsonObject event = payload.value(QStringLiteral("event")).toObject();
            const QString eventBroadcaster = event.value(eventType == QStringLiteral("channel.raid")
                ? QStringLiteral("to_broadcaster_user_id") : QStringLiteral("broadcaster_user_id")).toString();
            if (messageId.isEmpty() || eventType.isEmpty() || at == 0 ||
                !payload.value(QStringLiteral("event")).isObject() || eventBroadcaster != userId) {
                emit q->eventCoverageChanged(false, QStringLiteral("A Twitch event was incomplete; observed event totals may be incomplete."));
                return;
            }
            // Persistent message-ID deduplication is part of SessionStats so it
            // survives an OBS restart and commits alongside the counters.
            emit q->eventReceived(messageId, eventType, event, at);
        } else if (type == QStringLiteral("revocation")) {
            const QString revokedType = payload.value(QStringLiteral("subscription")).toObject()
                                            .value(QStringLiteral("type")).toString();
            supportedTypes.remove(revokedType);
            failedTypes.insert(revokedType);
            publishCapabilities();
            emit q->requestFailed(QStringLiteral("events"),
                                  QStringLiteral("Twitch revoked %1. Connect again if permissions changed.").arg(revokedType));
            announceEventConnection();
        }
    }
};

TwitchClient::TwitchClient(QObject *parent) : QObject(parent), d(std::make_unique<Private>(this)) {}
TwitchClient::~TwitchClient() = default;

void TwitchClient::setClientId(const QString &clientId)
{
    const QString cleaned = clientId.trimmed();
    if (cleaned == d->appId)
        return;
    d->resetNetwork();
    d->clearTokens();
    d->appId = cleaned;
    d->storageWarningShown = false;
    emit capabilitiesChanged({}, {});
    emit eventCoverageChanged(false, QStringLiteral("Twitch app changed"));
    emit loggedOut();
}

QString TwitchClient::clientId() const { return d->appId; }
void TwitchClient::restoreSession() { d->restore(); }
void TwitchClient::beginDeviceLogin() { d->beginDevice(); }
void TwitchClient::cancelDeviceLogin()
{
    if (d->authenticated || !d->deviceFlow)
        return;
    d->resetNetwork();
    d->clearTokens();
    QString error;
    CredentialStore::remove(d->appId, &error);
    emit authStateChanged(QStringLiteral("disconnected"), QStringLiteral("Twitch sign-in cancelled."));
    if (!error.isEmpty())
        emit requestFailed(QStringLiteral("storage"), error);
}
void TwitchClient::disconnectAccount() { d->disconnectAccount(QStringLiteral("Connect your Twitch account")); }
void TwitchClient::requestStream() { d->fetchStream(); }
void TwitchClient::stop() { d->resetNetwork(); }

} // namespace twitchstats
