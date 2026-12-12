#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/bmem.h>
#include <QDateTime>
#include <QMainWindow>
#include <QPointer>
#include <QTimer>
#include "stats_controller.hpp"
#include "stats_dock.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-twitch-stats", "en-US")
MODULE_EXPORT const char *obs_module_description(void)
{
    return "Native Twitch session statistics with transparent freshness and coverage.";
}
MODULE_EXPORT const char *obs_module_name(void) { return "Twitch Stats Dock"; }
MODULE_EXPORT const char *obs_module_author(void) { return "DQStudios"; }

namespace {
constexpr const char *dockId = "dqstudios.twitch-stats";
QPointer<twitchstats::StatsDock> dock;
QPointer<twitchstats::StatsController> controller;
QPointer<QTimer> outputTimer;
std::uint64_t previousBytes = 0;
qint64 previousAt = 0;

void cleanup()
{
    if (outputTimer) { outputTimer->stop(); delete outputTimer; }
    if (controller) { controller->shutdown(); delete controller; }
    if (dock) { obs_frontend_remove_dock(dockId); dock.clear(); }
    previousBytes = 0;
    previousAt = 0;
}

void createDock()
{
    if (dock) return;
    auto *window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    if (!window) return;
    dock = new twitchstats::StatsDock(window);
    if (!obs_frontend_add_dock_by_id(dockId, "Twitch Stats Dock", dock)) {
        delete dock;
        dock.clear();
        return;
    }
    char *configPath = obs_module_config_path("");
    const QString path = QString::fromUtf8(configPath ? configPath : "");
    bfree(configPath);
    if (path.isEmpty()) { cleanup(); return; }
    controller = new twitchstats::StatsController(dock, path, window);
    outputTimer = new QTimer(window);
    outputTimer->setInterval(1000);
    QObject::connect(outputTimer, &QTimer::timeout, window, [] {
        if (!controller) return;
        obs_output_t *output = obs_frontend_get_streaming_output();
        if (!output || !obs_output_active(output)) {
            controller->setOutputHealth(-1, -1, -1);
            previousBytes = 0;
            previousAt = 0;
        } else {
            const auto now = QDateTime::currentMSecsSinceEpoch();
            const auto bytes = obs_output_get_total_bytes(output);
            const auto frames = obs_output_get_total_frames(output);
            const auto dropped = obs_output_get_frames_dropped(output);
            const double kbps = previousAt > 0 && now > previousAt && bytes >= previousBytes
                ? double(bytes - previousBytes) * 8.0 / double(now - previousAt) : -1;
            controller->setOutputHealth(kbps, obs_get_active_fps(), frames > 0 ? 100.0 * dropped / frames : 0.0);
            previousBytes = bytes;
            previousAt = now;
        }
        if (output) obs_output_release(output);
    });
    outputTimer->start();
    controller->start();
}

void onFrontendEvent(enum obs_frontend_event event, void *)
{
    if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) createDock();
    if (event == OBS_FRONTEND_EVENT_EXIT) cleanup();
}
}

bool obs_module_load(void)
{
    obs_frontend_add_event_callback(onFrontendEvent, nullptr);
    return true;
}

void obs_module_unload(void)
{
    obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
    cleanup();
}
