#pragma once

#include <QObject>
#include <QTimer>

#include <atomic>
#include <memory>

class QQuickWindow;
class ResourceMonitor;

namespace span::application {
class SettingsStore;
class WindowTransitionCoordinator;
}


namespace span::terminal {
class TerminalManager;
}

namespace span::application::diagnostics {

class UiHealthMonitor final : public QObject {
    Q_OBJECT

public:
    UiHealthMonitor(span::application::WindowTransitionCoordinator *transition,
                    span::terminal::TerminalManager *terminals, ResourceMonitor *resources,
                    span::application::SettingsStore *settings, QQuickWindow *window,
                    const QString &diagnosticDirectory = {}, int stallThresholdMs = 2000, QObject *parent = nullptr);

    ~UiHealthMonitor() override;

    void start();
    void setIdle(bool idle);

private:
    struct Snapshot;

    void pulse();
    void applyHeartbeatInterval();
    static void recordRing(Snapshot *snapshot, quint8 eventCode, quint16 detail);
    static void writeStallReport(const Snapshot &snapshot, quint64 stallEpoch,
                                 quint64 lagMs);
    static void writeRecoveredRecord(const Snapshot &snapshot,
                                     quint64 stallEpoch, quint64 lagMs);
    static void watchdogLoop(const std::shared_ptr<Snapshot> &snapshot);


    span::application::WindowTransitionCoordinator *m_transition = nullptr;
    span::terminal::TerminalManager *m_terminals = nullptr;
    ResourceMonitor *m_resources = nullptr;
    span::application::SettingsStore *m_settings = nullptr;

    QQuickWindow *m_window = nullptr;
    QTimer m_heartbeatTimer;
    std::shared_ptr<Snapshot> m_snapshot;
    std::atomic_bool m_started{false};
    bool m_idle = false;
};

}
