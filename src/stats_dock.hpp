#pragma once

#include "view_state.hpp"

#include <QUrl>
#include <QWidget>
#include <array>

class QLabel;
class QPushButton;
class QAction;
class QFrame;
class QResizeEvent;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;

namespace twitchstats {
class AudienceGraph;

class StatsDock final : public QWidget {
    Q_OBJECT
public:
    explicit StatsDock(QWidget *parent = nullptr);
    void setState(const ViewState &state);
    void showDeviceCode(QString code, QUrl verificationUrl, int expiresIn);
    void showAuthMessage(QString message);
    void setClientId(QString clientId);
    void setCompact(bool compact);

signals:
    void connectRequested();
    void cancelLoginRequested();
    void disconnectRequested();
    void clientIdChanged(QString clientId);
    void refreshRequested();
    void exportRequested();
    void summaryRequested();
    void compactChanged(bool compact);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateTimeLabels();
    bool editClientId();
    void beginConnect();
    void clearDeviceCode();
    void updateCompactText();

    ViewState state_;
    QString clientId_;
    QString deviceCode_;
    QUrl verificationUrl_;
    qint64 codeExpiresAtMs_ = 0;
    bool compact_ = false;
    QAction *compactAction_ = nullptr;
    QVBoxLayout *outerLayout_ = nullptr;
    QVBoxLayout *bodyLayout_ = nullptr;
    QWidget *metadata_ = nullptr;
    QFrame *hero_ = nullptr;
    QFrame *compactHero_ = nullptr;
    QWidget *eventsPanel_ = nullptr;
    QWidget *compactEventsPanel_ = nullptr;
    QLabel *healthHeading_ = nullptr;
    QFrame *health_ = nullptr;
    QStackedWidget *pages_ = nullptr;
    QWidget *devicePanel_ = nullptr;
    QLabel *account_ = nullptr;
    QLabel *liveBadge_ = nullptr;
    QLabel *uptime_ = nullptr;
    QLabel *compactUptime_ = nullptr;
    QLabel *title_ = nullptr;
    QLabel *category_ = nullptr;
    QLabel *viewers_ = nullptr;
    QLabel *average_ = nullptr;
    QLabel *peak_ = nullptr;
    QLabel *compactViewers_ = nullptr;
    QLabel *compactAverage_ = nullptr;
    QLabel *compactPeak_ = nullptr;
    QLabel *status_ = nullptr;
    QLabel *freshness_ = nullptr;
    QLabel *coverage_ = nullptr;
    QLabel *eventStatus_ = nullptr;
    QLabel *activity_ = nullptr;
    QLabel *authMessage_ = nullptr;
    QLabel *codeLabel_ = nullptr;
    QLabel *codeTime_ = nullptr;
    QPushButton *connectButton_ = nullptr;
    QPushButton *openTwitch_ = nullptr;
    QPushButton *copyCode_ = nullptr;
    QPushButton *cancelCode_ = nullptr;
    QToolButton *activityToggle_ = nullptr;
    AudienceGraph *graph_ = nullptr;
    std::array<QLabel *, 8> eventValues_{};
    std::array<QLabel *, 8> compactEventValues_{};
    std::array<QLabel *, 3> healthValues_{};
    QTimer *tick_ = nullptr;
};
}
