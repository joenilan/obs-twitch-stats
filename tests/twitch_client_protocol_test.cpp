#include <QtCore>
#include <QtNetwork>
#include <QtWebSockets>
#include <cassert>
#include <iostream>
#include <cstdlib>
// These checks also run in Release/RelWithDebInfo builds where NDEBUG is set.
#undef assert
#define assert(expression) do { if (!(expression)) { \
    std::cerr << "Check failed: " #expression << " at line " << __LINE__ << '\n'; \
    std::abort(); } } while (false)
#define private public
#include "../src/twitch_client.hpp"
#undef private
#include "../src/twitch_client.cpp"
#include "../src/credential_store.cpp"

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    using namespace twitchstats;
    assert(form({{"refresh_token", "a+b/c=d& f"}}) == "refresh_token=a%2Bb%2Fc%3Dd%26%20f");
    assert(timestampMs("2026-12-12T12:13:14.123456789Z") ==
           QDateTime::fromString("2026-12-12T12:13:14.123Z", Qt::ISODateWithMs).toMSecsSinceEpoch());
    assert(!isTwitchVerificationUrl(QUrl("https://twitch.tv.attacker.invalid/activate")));
    assert(!isTwitchVerificationUrl(QUrl("https://evil@www.twitch.tv/activate")));
    assert(isTwitchVerificationUrl(QUrl("https://www.twitch.tv/activate?device-code=ABCD")));
    assert(!isTwitchReconnectUrl(QUrl("ws://eventsub.wss.twitch.tv/ws")));

    TwitchClient client;
    int events = 0, gaps = 0;
    qint64 receivedAt = 0;
    QString state;
    QObject::connect(&client, &TwitchClient::authStateChanged, [&](QString s, QString) { state = s; });
    client.beginDeviceLogin();
    assert(state == "configuration_required");
    auto *p = client.d.get();
    p->userId = "1234";
    QObject::connect(&client, &TwitchClient::eventReceived,
                     [&](QString, QString, QJsonObject, qint64 at) { ++events; receivedAt = at; });
    QObject::connect(&client, &TwitchClient::eventCoverageChanged,
                     [&](bool connected, QString) { if (!connected) ++gaps; });
    auto *socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, p);
    p->activeSocket = socket;
    p->sessionId = "fixture-session";
    QJsonObject message{
        {"metadata", QJsonObject{{"message_type", "notification"}, {"message_id", "test-event"},
                                  {"message_timestamp", "2026-12-12T12:13:14.123456789Z"}}},
        {"payload", QJsonObject{{"subscription", QJsonObject{{"type", "channel.cheer"}}},
                                {"event", QJsonObject{{"broadcaster_user_id", "1234"}, {"bits", 100}}}}}};
    p->receiveSocketMessage(socket, QString::fromUtf8(QJsonDocument(message).toJson()));
    assert(events == 1);
    assert(receivedAt == timestampMs("2026-12-12T12:13:14.123Z"));
    auto payload = message["payload"].toObject();
    payload["event"] = QJsonObject{{"broadcaster_user_id", "9999"}, {"bits", 100}};
    message["payload"] = payload;
    p->receiveSocketMessage(socket, QString::fromUtf8(QJsonDocument(message).toJson()));
    assert(events == 1 && gaps == 1);
    p->receiveSocketMessage(socket, "not json");
    assert(events == 1 && gaps == 2);

    p->supportedTypes.insert("channel.cheer");
    QJsonObject revoke{{"metadata", QJsonObject{{"message_type", "revocation"}}},
                       {"payload", QJsonObject{{"subscription", QJsonObject{{"type", "channel.cheer"}}}}}};
    p->receiveSocketMessage(socket, QString::fromUtf8(QJsonDocument(revoke).toJson()));
    assert(!p->supportedTypes.contains("channel.cheer"));
    assert(p->failedTypes.contains("channel.cheer"));

    p->supportedTypes.insert("channel.follow");
    p->pendingTypes.insert("channel.chat.message");
    p->subscriptionPending = 1;
    auto *replacement = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, p);
    p->handoverSocket = replacement;
    QJsonObject welcome{{"metadata", QJsonObject{{"message_type", "session_welcome"}}},
                        {"payload", QJsonObject{{"session", QJsonObject{{"id", "new-session"},
                                                                          {"keepalive_timeout_seconds", 10}}}}}};
    p->receiveSocketMessage(replacement, QString::fromUtf8(QJsonDocument(welcome).toJson()));
    assert(p->activeSocket == replacement && p->handoverSocket == nullptr);
    assert(p->sessionId == "new-session");
    assert(p->supportedTypes.contains("channel.follow"));
    assert(p->failedTypes.contains("channel.chat.message") && p->subscriptionPending == 0);
    client.stop();
    assert(p->activeSocket == nullptr && p->handoverSocket == nullptr);
    assert(!p->running);
    std::cout << "PASS: OAuth form encoding, nanosecond timestamps, verification URL checks, "
                 "missing client ID, account isolation, malformed events, revocation, "
                 "directed handover, and shutdown. No network requests or live credentials used.\n";
}
