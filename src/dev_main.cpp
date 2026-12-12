#include "stats_controller.hpp"
#include "stats_dock.hpp"
#include <QApplication>
#include <QStandardPaths>
#include <QDir>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("Twitch Stats Dock Dev");
    QApplication::setOrganizationName("DQStudios");
    twitchstats::StatsDock dock;
    dock.setWindowTitle("Twitch Stats Dock — native development harness");
    dock.resize(370, 900);
    const auto path = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    twitchstats::StatsController controller(&dock, path);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &controller, &twitchstats::StatsController::shutdown);
    dock.show();
    controller.start();
    return app.exec();
}
