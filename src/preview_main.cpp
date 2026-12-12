#include "stats_dock.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QPalette>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

// Native development harness: exactly the widget used by the OBS plugin.
// It does not connect to Twitch or claim its generated fixture data is live.
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Twitch Stats — native preview"));
    QApplication::setStyle(QStringLiteral("Fusion"));
    QPalette palette;
    palette.setColor(QPalette::Window, QColor("#15171c"));
    palette.setColor(QPalette::WindowText, QColor("#e9eaf0"));
    palette.setColor(QPalette::Base, QColor("#20232b"));
    palette.setColor(QPalette::Text, QColor("#e9eaf0"));
    palette.setColor(QPalette::Button, QColor("#2a2e39"));
    palette.setColor(QPalette::ButtonText, QColor("#e9eaf0"));
    palette.setColor(QPalette::Highlight, QColor("#8f6acb"));
    app.setPalette(palette);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Native UI preview. No Twitch connection is made."));
    parser.addHelpOption();
    QCommandLineOption sample(QStringLiteral("sample"), QStringLiteral("Show explicitly labeled generated sample data."));
    QCommandLineOption expanded(QStringLiteral("expanded"), QStringLiteral("Show the optional expanded layout instead of the default compact dock."));
    QCommandLineOption screenshot(QStringLiteral("screenshot"), QStringLiteral("Save the native widget to a PNG and exit."), QStringLiteral("path"));
    QCommandLineOption widthOption(QStringLiteral("width"), QStringLiteral("Preview width in pixels (280–800)."), QStringLiteral("pixels"), QStringLiteral("370"));
    QCommandLineOption heightOption(QStringLiteral("height"), QStringLiteral("Preview height in pixels (350–1600)."), QStringLiteral("pixels"), QStringLiteral("500"));
    parser.addOption(sample);
    parser.addOption(expanded);
    parser.addOption(screenshot);
    parser.addOption(widthOption);
    parser.addOption(heightOption);
    parser.process(app);

    QWidget window;
    window.setWindowTitle(QStringLiteral("Twitch Stats — native UI preview"));
    auto *layout = new QVBoxLayout(&window);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *notice = new QLabel(parser.isSet(sample)
                                 ? QStringLiteral("SAMPLE DATA · NATIVE UI PREVIEW")
                                 : QStringLiteral("NATIVE UI PREVIEW · NOT CONNECTED"), &window);
    notice->setTextFormat(Qt::PlainText);
    notice->setAlignment(Qt::AlignCenter);
    notice->setStyleSheet(QStringLiteral("background: #45371f; color: #f3d69c; font-size: 10px; "
                                        "font-weight: 600; padding: 8px;"));
    layout->addWidget(notice);
    auto *dock = new twitchstats::StatsDock(&window);
    dock->setCompact(!parser.isSet(expanded));
    layout->addWidget(dock, 1);
    if (parser.isSet(sample)) {
        twitchstats::ViewState state;
        const auto now = QDateTime::currentMSecsSinceEpoch();
        state.authenticated = true;
        state.live = true;
        state.eventsConnected = true;
        state.account = QStringLiteral("Example channel");
        state.title = QStringLiteral("An evening of games and good company");
        state.category = QStringLiteral("Just Chatting");
        state.startedAtMs = now - (2 * 3600 + 14 * 60 + 38) * qint64(1000);
        state.checkedAtMs = now - 8000;
        state.status = QStringLiteral("Preview only · no Twitch data has been fetched");
        state.coverage = QStringLiteral("Sample fixture · a blank section illustrates an observation gap");
        state.eventStatus = QStringLiteral("Sample fixture · observed counters are separate from billing totals");
        double weightedSum = 0;
        qint64 coveredMs = 0;
        int peak = 0;
        for (int i = 0; i < 121; ++i) {
            // A deliberate missing interval demonstrates the actual gap drawing.
            if (i >= 57 && i <= 62)
                continue;
            const qint64 time = state.checkedAtMs - (120 - i) * qint64(15000);
            const int viewers = std::max(0, int(std::round(39 + 0.31 * i + 7 * std::sin(i / 8.0) +
                                                          4 * std::cos(i / 3.1))));
            if (!state.viewerHistory.isEmpty()) {
                const qint64 interval = time - qint64(state.viewerHistory.last().x());
                if (interval <= 45000) {
                    weightedSum += state.viewerHistory.last().y() * interval;
                    coveredMs += interval;
                }
            }
            state.viewerHistory.append(QPointF(double(time), viewers));
            peak = std::max(peak, viewers);
        }
        state.viewers = int(state.viewerHistory.last().y());
        state.average = weightedSum / coveredMs;
        state.peak = peak;
        state.follows = 8;
        state.subscriptionEvents = 3;
        state.gifts = 10;
        state.resubNotices = 2;
        state.bits = 1250;
        state.raids = 1;
        state.activeChatters = 21;
        state.messagesLastMinute = 32;
        state.outputKbps = 5988;
        state.outputFps = 60;
        state.droppedPercent = 0;
        state.activity = QStringList{
            QStringLiteral("Sample · Incoming raid from example_streamer"),
            QStringLiteral("Sample · 5 gifted subscriptions"),
            QStringLiteral("Sample · New follow")};
        dock->setState(state);
    }
    QObject::connect(dock, &twitchstats::StatsDock::connectRequested, dock, [dock] {
        dock->showAuthMessage(QStringLiteral("This UI harness does not contact Twitch. Use the OBS plugin to connect."));
    });
    window.resize(std::clamp(parser.value(widthOption).toInt(), 280, 800),
                  std::clamp(parser.value(heightOption).toInt(), 350, 1600));
    window.show();
    if (parser.isSet(screenshot)) {
        const QString path = QFileInfo(parser.value(screenshot)).absoluteFilePath();
        QTimer::singleShot(200, &window, [&app, &window, path] {
            QDir().mkpath(QFileInfo(path).absolutePath());
            app.exit(window.grab().save(path, "PNG") ? 0 : 2);
        });
    }
    return app.exec();
}
