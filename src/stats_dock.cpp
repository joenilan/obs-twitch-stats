#include "stats_dock.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <utility>

namespace twitchstats {
namespace {

QString countText(qint64 value)
{
    return value < 0 ? QStringLiteral("—") : QLocale().toString(value);
}

QString elapsedText(qint64 milliseconds)
{
    const qint64 seconds = std::max<qint64>(0, milliseconds / 1000);
    return QStringLiteral("%1:%2:%3")
        .arg(seconds / 3600, 2, 10, QLatin1Char('0'))
        .arg((seconds / 60) % 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

QLabel *label(const QString &text, QWidget *parent, const char *name = nullptr)
{
    auto *result = new QLabel(text, parent);
    result->setTextFormat(Qt::PlainText);
    if (name)
        result->setObjectName(QString::fromLatin1(name));
    return result;
}

QFrame *card(QWidget *parent, const char *name)
{
    auto *result = new QFrame(parent);
    result->setObjectName(QString::fromLatin1(name));
    result->setFrameShape(QFrame::NoFrame);
    return result;
}

void setBadge(QLabel *badge, const QString &text, const QString &state)
{
    badge->setText(text);
    if (badge->property("state").toString() == state)
        return;
    badge->setProperty("state", state);
    badge->style()->unpolish(badge);
    badge->style()->polish(badge);
}

}

// Draws the samples themselves. A gap has no line or area; no interpolation
// makes an unobserved period appear to have been measured.
class AudienceGraph final : public QWidget {
public:
    explicit AudienceGraph(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumHeight(108);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAccessibleName(QStringLiteral("Sampled audience graph"));
        setToolTip(QStringLiteral("Twitch viewer counts as fetched by this dock. "
                                  "Blank sections indicate missing observations. "
                                  "Twitch does not provide the measurement time of each count."));
    }

    void setSamples(const QVector<QPointF> &samples, bool stale)
    {
        samples_ = samples;
        stale_ = stale;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QFont small = font();
        small.setPointSizeF(8.0);
        painter.setFont(small);
        const QRectF plot(2, 8, std::max(1, width() - 38), std::max(1, height() - 32));
        QColor accent = stale_ ? QColor("#b79567") : QColor("#af91ff");
        if (samples_.isEmpty()) {
            painter.setPen(QColor("#2d3038"));
            painter.drawLine(plot.bottomLeft(), plot.bottomRight());
            painter.setPen(QColor("#8c919f"));
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("Waiting for viewer samples"));
            return;
        }
        double maximum = 1;
        int firstValid = -1;
        int lastValid = -1;
        for (int i = 0; i < samples_.size(); ++i) {
            const auto &point = samples_[i];
            if (!std::isfinite(point.x()) || !std::isfinite(point.y()))
                continue;
            if (firstValid < 0)
                firstValid = i;
            lastValid = i;
            maximum = std::max(maximum, point.y());
        }
        if (firstValid < 0)
            return;
        maximum = std::ceil(maximum * 1.12);
        const double first = samples_[firstValid].x();
        const double last = samples_[lastValid].x();
        const double span = std::max(15000.0, last - first);
        const auto project = [&](const QPointF &point) {
            return QPointF(plot.left() + (point.x() - first) / span * plot.width(),
                           plot.bottom() - point.y() / maximum * plot.height());
        };
        painter.setPen(QColor("#2b2e36"));
        for (int i = 0; i <= 2; ++i) {
            const qreal y = plot.bottom() - plot.height() * i / 2.0;
            painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            painter.setPen(QColor("#7e8594"));
            painter.drawText(QRectF(plot.right() + 5, y - 7, 32, 14),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             QLocale().toString(qRound64(maximum * i / 2.0)));
            painter.setPen(QColor("#2b2e36"));
        }
        int segmentStart = firstValid;
        while (segmentStart < samples_.size()) {
            if (!std::isfinite(samples_[segmentStart].x()) || !std::isfinite(samples_[segmentStart].y())) {
                ++segmentStart;
                continue;
            }
            int segmentEnd = segmentStart + 1;
            while (segmentEnd < samples_.size() &&
                   std::isfinite(samples_[segmentEnd].x()) && std::isfinite(samples_[segmentEnd].y()) &&
                   samples_[segmentEnd].x() > samples_[segmentEnd - 1].x() &&
                   samples_[segmentEnd].x() - samples_[segmentEnd - 1].x() <= 45000)
                ++segmentEnd;
            QPainterPath line;
            const QPointF start = project(samples_[segmentStart]);
            line.moveTo(start);
            QPointF previous = start;
            for (int i = segmentStart + 1; i < segmentEnd; ++i) {
                const QPointF current = project(samples_[i]);
                line.lineTo(current.x(), previous.y());
                line.lineTo(current);
                previous = current;
            }
            if (segmentEnd - segmentStart > 1) {
                QPainterPath area = line;
                area.lineTo(previous.x(), plot.bottom());
                area.lineTo(start.x(), plot.bottom());
                area.closeSubpath();
                QLinearGradient gradient(plot.topLeft(), plot.bottomLeft());
                QColor top = accent;
                top.setAlpha(44);
                QColor bottom = accent;
                bottom.setAlpha(4);
                gradient.setColorAt(0, top);
                gradient.setColorAt(1, bottom);
                painter.fillPath(area, gradient);
                painter.setPen(QPen(accent, 1.7));
                painter.drawPath(line);
            } else {
                painter.setPen(Qt::NoPen);
                painter.setBrush(accent);
                painter.drawEllipse(start, 2.5, 2.5);
            }
            segmentStart = segmentEnd;
        }
        const QPointF finalPoint = project(samples_[lastValid]);
        painter.setPen(QPen(QColor("#1e2128"), 2));
        painter.setBrush(accent);
        painter.drawEllipse(finalPoint, 3.2, 3.2);
        painter.setPen(QColor("#858c9b"));
        const auto firstTime = QDateTime::fromMSecsSinceEpoch(qint64(first)).toLocalTime().toString("HH:mm");
        const auto lastTime = QDateTime::fromMSecsSinceEpoch(qint64(last)).toLocalTime().toString("HH:mm");
        painter.drawText(QRectF(plot.left(), plot.bottom() + 7, 65, 17), Qt::AlignLeft, firstTime);
        painter.drawText(QRectF(plot.right() - 65, plot.bottom() + 7, 65, 17), Qt::AlignRight, lastTime);
    }

private:
    QVector<QPointF> samples_;
    bool stale_ = false;
};

StatsDock::StatsDock(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("TwitchStatsDock"));
    setMinimumWidth(280);
    setWindowTitle(QStringLiteral("Twitch Stats"));
    setStyleSheet(QStringLiteral(R"QSS(
        QWidget#TwitchStatsDock { background: #15171c; color: #e9eaf0; font-size: 12px; }
        #TwitchStatsDock QLabel { color: #e9eaf0; background: transparent; }
        #TwitchStatsDock QLabel#Caption { color: #989eae; font-size: 11px; }
        #TwitchStatsDock QLabel#Section { color: #aeb4c2; font-size: 10px; font-weight: 600; }
        #TwitchStatsDock QLabel#Account { color: #e9eaf0; font-size: 13px; font-weight: 600; }
        #TwitchStatsDock QLabel#HeroValue { font-size: 42px; font-weight: 600; color: #f5f5fa; }
        #TwitchStatsDock QLabel#MetricValue { font-size: 23px; font-weight: 600; }
        #TwitchStatsDock QLabel#EventValue { font-size: 18px; font-weight: 600; }
        #TwitchStatsDock QLabel#HealthValue { font-size: 13px; font-weight: 600; }
        #TwitchStatsDock QLabel#CompactViewers { font-size: 28px; font-weight: 600; color: #f5f5fa; }
        #TwitchStatsDock QLabel#CompactMetric { font-size: 20px; font-weight: 600; }
        #TwitchStatsDock QLabel#CompactEventValue { font-size: 13px; font-weight: 600; }
        #TwitchStatsDock QLabel#CompactCaption { color: #989eae; font-size: 10px; }
        #TwitchStatsDock QLabel#Badge { border-radius: 4px; padding: 3px 6px; font-size: 10px; font-weight: 600; }
        #TwitchStatsDock QLabel#Badge[state="live"] { color: #f49ba7; background: #41252e; }
        #TwitchStatsDock QLabel#Badge[state="offline"] { color: #adb3c1; background: #2a2e37; }
        #TwitchStatsDock QLabel#Badge[state="stale"] { color: #eac48a; background: #443725; }
        #TwitchStatsDock QLabel#Coverage { color: #a5abbb; font-size: 11px; }
        #TwitchStatsDock QLabel#AuthMessage { color: #b1b7c6; font-size: 12px; }
        #TwitchStatsDock QLabel#DeviceCode { color: #d1c2ff; font-size: 27px; font-weight: 600; }
        #TwitchStatsDock QFrame#Hero { background: #1d2027; border: 1px solid #323641; border-radius: 10px; }
        #TwitchStatsDock QFrame#EventTile { background: #1c1f26; border: 1px solid #2b2f39; border-radius: 7px; }
        #TwitchStatsDock QFrame#Health { background: #1c1f26; border: 1px solid #2b2f39; border-radius: 7px; }
        #TwitchStatsDock QFrame#DevicePanel { background: #20232c; border: 1px solid #464053; border-radius: 8px; }
        #TwitchStatsDock QWidget#ScrollBody { background: #15171c; }
        #TwitchStatsDock QScrollArea { background: #15171c; border: 0; }
        #TwitchStatsDock QPushButton { background: #2a2e39; color: #e9eaf0; border: 1px solid #3b4150; border-radius: 6px; padding: 7px 10px; }
        #TwitchStatsDock QPushButton:hover { background: #343a47; border-color: #626b80; }
        #TwitchStatsDock QPushButton:pressed { background: #252935; }
        #TwitchStatsDock QPushButton:disabled { color: #737b8e; background: #21252e; border-color: #303541; }
        #TwitchStatsDock QPushButton#ConnectButton { background: #aa87f5; border-color: #aa87f5; color: #17121f; font-weight: 600; padding: 10px 14px; }
        #TwitchStatsDock QPushButton#ConnectButton:hover { background: #ba9bf8; }
        #TwitchStatsDock QToolButton { background: transparent; color: #b8bfcd; border: 0; border-radius: 4px; padding: 4px; }
        #TwitchStatsDock QToolButton:hover { background: #303541; color: #f1f2f6; }
        #TwitchStatsDock QToolButton::menu-indicator { image: none; }
        #TwitchStatsDock QScrollBar:vertical { background: #191c23; width: 7px; margin: 0; }
        #TwitchStatsDock QScrollBar::handle:vertical { background: #3a4050; border-radius: 3px; min-height: 24px; }
        #TwitchStatsDock QScrollBar::add-line:vertical, #TwitchStatsDock QScrollBar::sub-line:vertical { height: 0; }
        #TwitchStatsDock QScrollBar::add-page:vertical, #TwitchStatsDock QScrollBar::sub-page:vertical { background: transparent; }
    )QSS"));

    auto *outer = new QVBoxLayout(this);
    outerLayout_ = outer;
    outer->setContentsMargins(12, 12, 12, 10);
    outer->setSpacing(10);
    auto *header = new QHBoxLayout;
    header->setSpacing(8);
    auto *brand = label(QStringLiteral("TWITCH STATS"), this, "Section");
    header->addWidget(brand);
    header->addStretch();
    auto *settings = new QToolButton(this);
    settings->setText(QStringLiteral("•••"));
    settings->setAccessibleName(QStringLiteral("Stats settings"));
    settings->setToolTip(QStringLiteral("Settings and session actions"));
    settings->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(settings);
    compactAction_ = menu->addAction(QStringLiteral("Compact view"));
    compactAction_->setCheckable(true);
    connect(compactAction_, &QAction::toggled, this, &StatsDock::setCompact);
    menu->addSeparator();
    auto *refresh = menu->addAction(QStringLiteral("Check Twitch now"));
    connect(refresh, &QAction::triggered, this, &StatsDock::refreshRequested);
    auto *exportAction = menu->addAction(QStringLiteral("Export session…"));
    connect(exportAction, &QAction::triggered, this, &StatsDock::exportRequested);
    auto *summary = menu->addAction(QStringLiteral("Open Twitch stream summary"));
    connect(summary, &QAction::triggered, this, &StatsDock::summaryRequested);
    menu->addSeparator();
    auto *appId = menu->addAction(QStringLiteral("Developer app ID…"));
    connect(appId, &QAction::triggered, this, [this] { editClientId(); });
    auto *disconnectAction = menu->addAction(QStringLiteral("Disconnect Twitch"));
    connect(disconnectAction, &QAction::triggered, this, &StatsDock::disconnectRequested);
    connect(menu, &QMenu::aboutToShow, this, [this, refresh, exportAction, summary, disconnectAction] {
        refresh->setEnabled(state_.authenticated);
        exportAction->setEnabled(state_.checkedAtMs > 0);
        summary->setEnabled(state_.authenticated);
        disconnectAction->setEnabled(state_.authenticated);
    });
    settings->setMenu(menu);
    header->addWidget(settings);
    outer->addLayout(header);

    pages_ = new QStackedWidget(this);
    outer->addWidget(pages_, 1);

    auto *loginPage = new QWidget(pages_);
    auto *loginLayout = new QVBoxLayout(loginPage);
    loginLayout->setContentsMargins(7, 8, 7, 8);
    loginLayout->setSpacing(15);
    loginLayout->addStretch();
    auto *intro = label(QStringLiteral("Your stream,\nat a glance."), loginPage);
    intro->setStyleSheet(QStringLiteral("font-size: 26px; font-weight: 600;"));
    intro->setWordWrap(true);
    loginLayout->addWidget(intro);
    auto *description = label(QStringLiteral("Track audience trends and Twitch activity in a dock that stays with your broadcast."), loginPage, "AuthMessage");
    description->setWordWrap(true);
    loginLayout->addWidget(description);
    connectButton_ = new QPushButton(QStringLiteral("Connect Twitch"), loginPage);
    connectButton_->setObjectName(QStringLiteral("ConnectButton"));
    connect(connectButton_, &QPushButton::clicked, this, &StatsDock::beginConnect);
    loginLayout->addWidget(connectButton_);

    devicePanel_ = card(loginPage, "DevicePanel");
    auto *codeLayout = new QVBoxLayout(devicePanel_);
    codeLayout->setContentsMargins(13, 13, 13, 13);
    codeLayout->setSpacing(10);
    auto *codeIntro = label(QStringLiteral("Authorize this dock on Twitch"), devicePanel_, "Caption");
    codeIntro->setWordWrap(true);
    codeLayout->addWidget(codeIntro);
    codeLabel_ = label({}, devicePanel_, "DeviceCode");
    codeLabel_->setAlignment(Qt::AlignCenter);
    codeLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    codeLayout->addWidget(codeLabel_);
    codeTime_ = label({}, devicePanel_, "Caption");
    codeTime_->setAlignment(Qt::AlignCenter);
    codeLayout->addWidget(codeTime_);
    openTwitch_ = new QPushButton(QStringLiteral("Open Twitch to approve"), devicePanel_);
    connect(openTwitch_, &QPushButton::clicked, this, [this] {
        const auto host = verificationUrl_.host().toLower();
        if (verificationUrl_.scheme() == QLatin1String("https") &&
            (host == QLatin1String("www.twitch.tv") || host == QLatin1String("twitch.tv") ||
             host == QLatin1String("id.twitch.tv")))
            QDesktopServices::openUrl(verificationUrl_);
        else
            showAuthMessage(QStringLiteral("Twitch returned an unexpected approval address. Request a new code."));
    });
    codeLayout->addWidget(openTwitch_);
    auto *codeActions = new QHBoxLayout;
    copyCode_ = new QPushButton(QStringLiteral("Copy code"), devicePanel_);
    connect(copyCode_, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(deviceCode_);
        copyCode_->setText(QStringLiteral("Copied"));
    });
    cancelCode_ = new QPushButton(QStringLiteral("Cancel"), devicePanel_);
    connect(cancelCode_, &QPushButton::clicked, this, [this] {
        const bool expired = codeExpiresAtMs_ <= QDateTime::currentMSecsSinceEpoch();
        emit cancelLoginRequested();
        clearDeviceCode();
        if (expired)
            beginConnect();
    });
    codeActions->addWidget(copyCode_);
    codeActions->addWidget(cancelCode_);
    codeLayout->addLayout(codeActions);
    devicePanel_->hide();
    loginLayout->addWidget(devicePanel_);
    authMessage_ = label(QStringLiteral("Sign in on Twitch. Your password is never entered into this dock."), loginPage, "AuthMessage");
    authMessage_->setWordWrap(true);
    authMessage_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    loginLayout->addWidget(authMessage_);
    loginLayout->addStretch();
    auto *loginNote = label(QStringLiteral("Direct Twitch data · Local session history"), loginPage, "Caption");
    loginNote->setWordWrap(true);
    loginLayout->addWidget(loginNote);
    pages_->addWidget(loginPage);

    auto *scroll = new QScrollArea(pages_);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *body = new QWidget(scroll);
    body->setObjectName(QStringLiteral("ScrollBody"));
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout_ = bodyLayout;
    bodyLayout->setContentsMargins(0, 0, 2, 0);
    bodyLayout->setSpacing(12);

    auto *accountRow = new QHBoxLayout;
    account_ = label({}, body, "Account");
    account_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    accountRow->addWidget(account_, 1);
    compactUptime_ = label({}, body, "Caption");
    compactUptime_->setToolTip(QStringLiteral("Elapsed time since Twitch's reported broadcast start."));
    accountRow->addWidget(compactUptime_);
    liveBadge_ = label(QStringLiteral("OFFLINE"), body, "Badge");
    accountRow->addWidget(liveBadge_);
    bodyLayout->addLayout(accountRow);
    title_ = label({}, body);
    title_->setWordWrap(true);
    title_->setMaximumHeight(45);
    bodyLayout->addWidget(title_);
    metadata_ = new QWidget(body);
    auto *meta = new QHBoxLayout(metadata_);
    meta->setContentsMargins(0, 0, 0, 0);
    category_ = label({}, body, "Caption");
    category_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    uptime_ = label({}, body, "Caption");
    uptime_->setToolTip(QStringLiteral("Elapsed time since Twitch's reported broadcast start."));
    meta->addWidget(category_, 1);
    meta->addWidget(uptime_);
    bodyLayout->addWidget(metadata_);

    auto *hero = card(body, "Hero");
    hero_ = hero;
    auto *heroLayout = new QVBoxLayout(hero);
    heroLayout->setContentsMargins(14, 12, 12, 12);
    heroLayout->setSpacing(3);
    auto *viewersHeading = new QHBoxLayout;
    viewersHeading->addWidget(label(QStringLiteral("VIEWERS"), hero, "Section"));
    viewersHeading->addStretch();
    freshness_ = label({}, hero, "Caption");
    freshness_->setToolTip(QStringLiteral("When this dock last fetched a successful Twitch response. "
                                         "Twitch does not publish the underlying count's measurement time."));
    viewersHeading->addWidget(freshness_);
    heroLayout->addLayout(viewersHeading);
    viewers_ = label(QStringLiteral("—"), hero, "HeroValue");
    viewers_->setToolTip(QStringLiteral("Last viewer_count reported by Twitch's official API. "
                                       "A live count of zero is valid. API errors never become zero."));
    heroLayout->addWidget(viewers_);
    graph_ = new AudienceGraph(hero);
    heroLayout->addWidget(graph_);
    auto *sampledMetrics = new QHBoxLayout;
    auto *avgColumn = new QVBoxLayout;
    avgColumn->setSpacing(2);
    average_ = label(QStringLiteral("Collecting"), hero, "MetricValue");
    average_->setToolTip(QStringLiteral("Time-weighted average of sampled intervals, excluding gaps over 45 seconds "
                                       "and time before tracking began. This is not Twitch's official stream average."));
    avgColumn->addWidget(average_);
    avgColumn->addWidget(label(QStringLiteral("Sampled average"), hero, "Caption"));
    auto *peakColumn = new QVBoxLayout;
    peakColumn->setSpacing(2);
    peak_ = label(QStringLiteral("—"), hero, "MetricValue");
    peak_->setToolTip(QStringLiteral("Highest fetched viewer count during observed periods. "
                                    "A peak between checks may not be captured."));
    peakColumn->addWidget(peak_);
    peakColumn->addWidget(label(QStringLiteral("Sampled peak"), hero, "Caption"));
    sampledMetrics->addLayout(avgColumn, 1);
    sampledMetrics->addLayout(peakColumn, 1);
    heroLayout->addLayout(sampledMetrics);
    bodyLayout->addWidget(hero);

    compactHero_ = card(body, "Hero");
    auto *compactMetrics = new QHBoxLayout(compactHero_);
    compactMetrics->setContentsMargins(10, 8, 10, 8);
    compactMetrics->setSpacing(8);
    const auto addCompactMetric = [&](QLabel *&value, const QString &caption, const char *valueStyle,
                                      const QString &tooltip, int stretch) {
        auto *column = new QVBoxLayout;
        column->setSpacing(0);
        value = label(QStringLiteral("—"), compactHero_, valueStyle);
        value->setToolTip(tooltip);
        column->addWidget(value);
        column->addWidget(label(caption, compactHero_, "CompactCaption"));
        compactMetrics->addLayout(column, stretch);
    };
    addCompactMetric(compactViewers_, QStringLiteral("Viewers"), "CompactViewers", viewers_->toolTip(), 4);
    addCompactMetric(compactAverage_, QStringLiteral("Avg · sampled"), "CompactMetric", average_->toolTip(), 3);
    addCompactMetric(compactPeak_, QStringLiteral("Peak · sampled"), "CompactMetric", peak_->toolTip(), 3);
    bodyLayout->addWidget(compactHero_);
    coverage_ = label({}, body, "Coverage");
    coverage_->setWordWrap(true);
    bodyLayout->addWidget(coverage_);

    auto *activityHeader = new QHBoxLayout;
    activityHeader->addWidget(label(QStringLiteral("OBSERVED ACTIVITY"), body, "Section"));
    activityHeader->addStretch();
    bodyLayout->addLayout(activityHeader);
    eventsPanel_ = new QWidget(body);
    auto *events = new QGridLayout(eventsPanel_);
    events->setContentsMargins(0, 0, 0, 0);
    events->setHorizontalSpacing(7);
    events->setVerticalSpacing(7);
    const std::array<QString, 8> names = {
        QStringLiteral("Follows"), QStringLiteral("Subscription events"),
        QStringLiteral("Gift subs sent"), QStringLiteral("Resub notices"),
        QStringLiteral("Bits cheered"), QStringLiteral("Incoming raids"),
        QStringLiteral("Chatters · 5 min"), QStringLiteral("Messages · 60 sec")};
    const std::array<QString, 8> tips = {
        QStringLiteral("Follow events received while tracking. Disconnects or late starts can leave gaps."),
        QStringLiteral("Non-gift subscription events received. Events can include upgrades, conversions or trials; "
                       "this is not a count of payments. Gift and resub counters remain separate."),
        QStringLiteral("Total reported in gift-subscription events. May include promotional matching. "
                       "Recipient subscription events are not added again."),
        QStringLiteral("Resubscription announcements received. Not every renewal produces an announcement; "
                       "these can overlap subscription events."),
        QStringLiteral("Bits from channel.cheer events received. Other Bits uses are not included."),
        QStringLiteral("Incoming raid events received. This is not a count of retained viewers."),
        QStringLiteral("Distinct users who sent a message in this channel in the last five minutes. "
                       "Chatters are not video viewers. Messages sourced from another Shared Chat channel are excluded."),
        QStringLiteral("Messages received from this channel in the last 60 seconds. "
                       "This is an observed rolling count, not an extrapolated rate.")};
    for (size_t i = 0; i < names.size(); ++i) {
        auto *tile = card(body, "EventTile");
        tile->setToolTip(tips[i]);
        auto *tileLayout = new QVBoxLayout(tile);
        tileLayout->setContentsMargins(10, 8, 10, 8);
        tileLayout->setSpacing(2);
        eventValues_[i] = label(QStringLiteral("—"), tile, "EventValue");
        auto *name = label(names[i], tile, "Caption");
        name->setWordWrap(true);
        tileLayout->addWidget(eventValues_[i]);
        tileLayout->addWidget(name);
        events->addWidget(tile, int(i / 2), int(i % 2));
    }
    events->setColumnStretch(0, 1);
    events->setColumnStretch(1, 1);
    bodyLayout->addWidget(eventsPanel_);
    compactEventsPanel_ = new QWidget(body);
    auto *compactEvents = new QGridLayout(compactEventsPanel_);
    compactEvents->setContentsMargins(0, 0, 0, 0);
    compactEvents->setHorizontalSpacing(5);
    compactEvents->setVerticalSpacing(4);
    const std::array<QString, 8> compactNames = {
        QStringLiteral("Follows"), QStringLiteral("Sub events"),
        QStringLiteral("Gift subs"), QStringLiteral("Resub notices"),
        QStringLiteral("Bits cheered"), QStringLiteral("Raids"),
        QStringLiteral("Chatters · 5m"), QStringLiteral("Messages · 60s")};
    for (size_t i = 0; i < compactNames.size(); ++i) {
        auto *tile = card(compactEventsPanel_, "EventTile");
        tile->setToolTip(tips[i]);
        auto *row = new QHBoxLayout(tile);
        row->setContentsMargins(7, 6, 7, 6);
        row->setSpacing(3);
        auto *name = label(compactNames[i], tile, "CompactCaption");
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        compactEventValues_[i] = label(QStringLiteral("—"), tile, "CompactEventValue");
        compactEventValues_[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(name, 1);
        row->addWidget(compactEventValues_[i]);
        compactEvents->addWidget(tile, int(i / 2), int(i % 2));
    }
    compactEvents->setColumnStretch(0, 1);
    compactEvents->setColumnStretch(1, 1);
    bodyLayout->addWidget(compactEventsPanel_);
    eventStatus_ = label({}, body, "Coverage");
    eventStatus_->setWordWrap(true);
    bodyLayout->addWidget(eventStatus_);

    healthHeading_ = label(QStringLiteral("OBS OUTPUT"), body, "Section");
    bodyLayout->addWidget(healthHeading_);
    auto *health = card(body, "Health");
    health_ = health;
    auto *healthLayout = new QHBoxLayout(health);
    healthLayout->setContentsMargins(10, 10, 10, 10);
    const std::array<QString, 3> healthNames = {
        QStringLiteral("Bitrate"), QStringLiteral("FPS"), QStringLiteral("Dropped")};
    for (size_t i = 0; i < healthNames.size(); ++i) {
        auto *column = new QVBoxLayout;
        column->setSpacing(4);
        healthValues_[i] = label(QStringLiteral("—"), health, "HealthValue");
        column->addWidget(healthValues_[i]);
        column->addWidget(label(healthNames[i], health, "Caption"));
        healthLayout->addLayout(column, 1);
    }
    health->setToolTip(QStringLiteral("Local OBS output telemetry. This is separate from Twitch audience data."));
    bodyLayout->addWidget(health);

    activityToggle_ = new QToolButton(body);
    activityToggle_->setText(QStringLiteral("Recent activity"));
    activityToggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    activityToggle_->setArrowType(Qt::RightArrow);
    activityToggle_->setCheckable(true);
    activityToggle_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    activityToggle_->setStyleSheet(QStringLiteral("text-align: left;"));
    bodyLayout->addWidget(activityToggle_);
    activity_ = label({}, body, "Caption");
    activity_->setWordWrap(true);
    activity_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    activity_->hide();
    connect(activityToggle_, &QToolButton::toggled, this, [this](bool expanded) {
        activityToggle_->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        activity_->setVisible(expanded);
    });
    bodyLayout->addWidget(activity_);
    bodyLayout->addStretch();
    scroll->setWidget(body);
    pages_->addWidget(scroll);
    status_ = label({}, this, "Caption");
    status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    outer->addWidget(status_);
    tick_ = new QTimer(this);
    tick_->setInterval(1000);
    connect(tick_, &QTimer::timeout, this, &StatsDock::updateTimeLabels);
    tick_->start();
    setState(ViewState{});
    setCompact(true);
}

void StatsDock::setState(const ViewState &state)
{
    state_ = state;
    pages_->setCurrentIndex(state.authenticated ? 1 : 0);
    outerLayout_->setContentsMargins(compact_ && state.authenticated ? 8 : 12,
                                    compact_ && state.authenticated ? 8 : 12,
                                    compact_ && state.authenticated ? 8 : 12,
                                    compact_ && state.authenticated ? 6 : 10);
    outerLayout_->setSpacing(compact_ && state.authenticated ? 6 : 10);
    if (state.authenticated)
        clearDeviceCode();
    account_->setText(state.account.isEmpty() ? QStringLiteral("Twitch account") : state.account);
    account_->setToolTip(state.account);
    if (state.stale)
        setBadge(liveBadge_, QStringLiteral("STALE"), QStringLiteral("stale"));
    else if (state.live)
        setBadge(liveBadge_, QStringLiteral("LIVE"), QStringLiteral("live"));
    else
        setBadge(liveBadge_, QStringLiteral("OFFLINE"), QStringLiteral("offline"));
    title_->setText(state.title.isEmpty() ? (state.live ? QStringLiteral("Live on Twitch")
                                                      : QStringLiteral("Waiting for your next stream"))
                                        : state.title);
    title_->setToolTip(state.title);
    category_->setText(state.category.isEmpty() ? QStringLiteral("Twitch broadcast") : state.category);
    category_->setToolTip(state.category);
    viewers_->setText(state.viewers ? countText(*state.viewers) : QStringLiteral("—"));
    average_->setText(state.average ? QLocale().toString(*state.average, 'f', 1)
                                   : (state.live ? QStringLiteral("Collecting") : QStringLiteral("—")));
    average_->setStyleSheet(state.average ? QString() : QStringLiteral("font-size: 17px;"));
    peak_->setText(state.peak ? countText(*state.peak) : QStringLiteral("—"));
    compactViewers_->setText(viewers_->text());
    compactAverage_->setText(state.average ? QLocale().toString(*state.average, 'f', 1)
                                          : (state.live ? QStringLiteral("…") : QStringLiteral("—")));
    compactPeak_->setText(peak_->text());
    graph_->setSamples(state.viewerHistory, state.stale);
    coverage_->setText(state.coverage);
    const std::array<qint64, 8> values = {
        state.follows, state.subscriptionEvents, state.gifts, state.resubNotices,
        state.bits, state.raids, state.activeChatters, state.messagesLastMinute};
    for (size_t i = 0; i < values.size(); ++i) {
        eventValues_[i]->setText(countText(values[i]));
        compactEventValues_[i]->setText(countText(values[i]));
    }
    eventStatus_->setText(state.eventStatus.isEmpty()
                             ? (state.eventsConnected ? QStringLiteral("Events connected · counts cover observed periods")
                                                      : QStringLiteral("Waiting for event connection"))
                             : state.eventStatus);
    healthValues_[0]->setText(state.outputKbps < 0 ? QStringLiteral("—")
                                                : QStringLiteral("%1 kbps").arg(QLocale().toString(qRound64(state.outputKbps))));
    healthValues_[1]->setText(state.outputFps < 0 ? QStringLiteral("—") : QLocale().toString(state.outputFps, 'f', 2));
    healthValues_[2]->setText(state.droppedPercent < 0 ? QStringLiteral("—")
                                                     : QStringLiteral("%1%").arg(QLocale().toString(state.droppedPercent, 'f', 2)));
    activity_->setText(state.activity.isEmpty() ? QStringLiteral("No activity recorded yet.")
                                              : state.activity.mid(0, 20).join(QStringLiteral("\n\n")));
    status_->setText(state.status);
    status_->setStyleSheet(state.stale ? QStringLiteral("color: #e1bc83;") : QString());
    updateTimeLabels();
}

void StatsDock::showDeviceCode(QString code, QUrl verificationUrl, int expiresIn)
{
    deviceCode_ = std::move(code);
    verificationUrl_ = std::move(verificationUrl);
    codeExpiresAtMs_ = QDateTime::currentMSecsSinceEpoch() + qint64(std::max(0, expiresIn)) * 1000;
    codeLabel_->setText(deviceCode_);
    copyCode_->setText(QStringLiteral("Copy code"));
    openTwitch_->setEnabled(expiresIn > 0);
    copyCode_->setEnabled(expiresIn > 0);
    cancelCode_->setText(QStringLiteral("Cancel"));
    devicePanel_->show();
    connectButton_->hide();
    authMessage_->setText(QStringLiteral("Approve the connection on Twitch. This dock will connect automatically."));
    updateTimeLabels();
}

void StatsDock::showAuthMessage(QString message)
{
    authMessage_->setText(std::move(message));
}

void StatsDock::setClientId(QString clientId)
{
    clientId_ = std::move(clientId);
}

void StatsDock::setCompact(bool compact)
{
    const bool changed = compact_ != compact;
    compact_ = compact;
    {
        const QSignalBlocker blocker(compactAction_);
        compactAction_->setChecked(compact);
    }
    title_->setVisible(!compact);
    metadata_->setVisible(!compact);
    hero_->setVisible(!compact);
    compactHero_->setVisible(compact);
    compactUptime_->setVisible(compact);
    eventsPanel_->setVisible(!compact);
    compactEventsPanel_->setVisible(compact);
    healthHeading_->setVisible(!compact);
    health_->setVisible(!compact);
    activityToggle_->setVisible(!compact);
    activity_->setVisible(!compact && activityToggle_->isChecked());
    bodyLayout_->setSpacing(compact ? 7 : 12);
    for (auto *item : {coverage_, eventStatus_, status_}) {
        item->setWordWrap(!compact);
        item->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        item->setMaximumHeight(compact ? 17 : QWIDGETSIZE_MAX);
    }
    setState(state_);
    if (changed)
        emit compactChanged(compact);
}

void StatsDock::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateCompactText();
    QTimer::singleShot(0, this, [this] { updateCompactText(); });
}

void StatsDock::updateCompactText()
{
    if (!coverage_ || !eventStatus_ || !status_ || !freshness_)
        return;
    if (!compact_) {
        coverage_->setText(state_.coverage);
        status_->setText(state_.status);
        return;
    }
    const auto apply = [](QLabel *target, const QString &text) {
        target->setToolTip(text);
        target->setText(target->fontMetrics().elidedText(text, Qt::ElideRight, std::max(20, target->width())));
    };
    const QString checkedAndCoverage = state_.coverage.isEmpty()
                                           ? freshness_->text()
                                           : freshness_->text() + QStringLiteral(" · ") + state_.coverage;
    apply(coverage_, checkedAndCoverage);
    const QString events = state_.eventStatus.isEmpty()
                               ? (state_.eventsConnected ? QStringLiteral("Events connected · observed periods only")
                                                         : QStringLiteral("Waiting for event connection"))
                               : state_.eventStatus;
    apply(eventStatus_, events);
    apply(status_, state_.status);
}

bool StatsDock::editClientId()
{
    bool ok = false;
    QString value = QInputDialog::getText(
        this, QStringLiteral("Twitch app configuration"),
        QStringLiteral("Public Twitch app Client ID\n\n"
                       "Development builds require the ID of a registered Public Twitch application. "
                       "This is an app identifier, not your password or a client secret."),
        QLineEdit::Normal, clientId_, &ok);
    value = value.trimmed();
    if (!ok || value.isEmpty())
        return false;
    if (value != clientId_) {
        clientId_ = value;
        emit clientIdChanged(clientId_);
    }
    return true;
}

void StatsDock::beginConnect()
{
    if (clientId_.isEmpty() && !editClientId())
        return;
    clearDeviceCode();
    authMessage_->setText(QStringLiteral("Requesting a secure sign-in code from Twitch…"));
    emit connectRequested();
}

void StatsDock::clearDeviceCode()
{
    devicePanel_->hide();
    connectButton_->show();
    deviceCode_.clear();
    verificationUrl_.clear();
    codeExpiresAtMs_ = 0;
}

void StatsDock::updateTimeLabels()
{
    const auto now = QDateTime::currentMSecsSinceEpoch();
    uptime_->setText(state_.live && state_.startedAtMs > 0
                         ? elapsedText(now - state_.startedAtMs)
                         : QStringLiteral("—"));
    compactUptime_->setText(uptime_->text());
    if (state_.checkedAtMs <= 0) {
        freshness_->setText(QStringLiteral("No check yet"));
    } else {
        const auto seconds = std::max<qint64>(0, (now - state_.checkedAtMs) / 1000);
        if (seconds < 60)
            freshness_->setText(QStringLiteral("Checked %1s ago").arg(seconds));
        else if (seconds < 3600)
            freshness_->setText(QStringLiteral("Checked %1m ago").arg(seconds / 60));
        else
            freshness_->setText(QStringLiteral("Checked %1h ago").arg(seconds / 3600));
    }
    if (codeExpiresAtMs_ > 0 && !devicePanel_->isHidden()) {
        const auto remaining = std::max<qint64>(0, (codeExpiresAtMs_ - now + 999) / 1000);
        if (remaining == 0) {
            codeTime_->setText(QStringLiteral("Code expired"));
            openTwitch_->setEnabled(false);
            copyCode_->setEnabled(false);
            cancelCode_->setText(QStringLiteral("Try again"));
        } else {
            codeTime_->setText(QStringLiteral("Expires in %1:%2")
                                   .arg(remaining / 60)
                                   .arg(remaining % 60, 2, 10, QLatin1Char('0')));
        }
    }
    updateCompactText();
}

}
