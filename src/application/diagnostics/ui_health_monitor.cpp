#include "application/diagnostics/ui_health_monitor.h"

#include "core/product_paths.h"
#include "platform/gui_thread_stack.h"
#include "application/settings_store.h"
#include "application/window_transition_coordinator.h"
#include "monitoring/resource_monitor.h"
#include "terminal/api/terminal_manager.h"
#include "terminal/api/terminal_session.h"

#include <QCoreApplication>
#include <QDir>
#include <QQuickWindow>
#include <QThread>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

namespace span::application::diagnostics {
namespace {

constexpr int kHeartbeatMs = 250;
constexpr int kWatchdogPollMs = 250;
constexpr int kIdleBackoff = 5;
constexpr size_t kStallReportCapacity = 12288;
constexpr size_t kStackSampleCapacity = 4096;

quint64 monotonicMilliseconds()
{
    return quint64(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

quint64 currentThreadId()
{
    return quint64(quintptr(QThread::currentThreadId()));
}

// Use std streams only: GUI thread may hold Qt locks during a stall.
void writeAll(const std::filesystem::path &path, std::ios::openmode mode, const char *text, size_t length)
{
    std::ofstream log(path, std::ios::binary | mode);
    if (log && text && length > 0) {
        log.write(text, std::streamsize(length));
        log.flush();
    }
}

}

struct UiHealthMonitor::Snapshot {
    std::mutex wakeMutex;
    std::condition_variable wake;
    std::atomic_bool stopping{false};
    std::atomic_bool paused{false};
    std::atomic<quint64> lastHeartbeatMs{0};
    std::atomic<quint64> heartbeatSerial{0};
    std::atomic<int> heartbeatSlackMs{0};
    std::atomic<int> watchdogPollMs{kWatchdogPollMs};
    std::atomic<unsigned> watchdogPollEpoch{0};
    std::atomic<quint64> guiThreadId{0};
    std::atomic<quint64> transitionEpoch{0};
    std::atomic<quint64> visualCommitRevision{0};
    std::atomic<int> transitionPhase{0};
    std::atomic<int> windowState{0};
    std::atomic<int> windowWidth{0};
    std::atomic<int> windowHeight{0};
    std::atomic<int> sessionCount{0};
    std::atomic<qint64> pendingInputBytes{0};
    std::atomic<qint64> pendingOutputBytes{0};
    std::atomic<int> resourceSampleDepth{0};
    std::atomic<int> resourceGpuCounterStatus{0};
    std::atomic<int> persistenceQueueDepth{0};
    std::atomic<unsigned> ringWrite{0};
    std::array<std::atomic<quint64>, 32> ring{};
    std::filesystem::path logPath;
    int stallThresholdMs = 2000;
    std::shared_ptr<span::platform::GuiThreadStackTarget> guiStackTarget;
};

void UiHealthMonitor::recordRing(Snapshot *snapshot,
                                 quint8 eventCode, quint16 detail)
{
    if (!snapshot) {
        return;
    }
    const quint64 packed = (monotonicMilliseconds() << 24)
        | (static_cast<quint64>(eventCode) << 16)
        | static_cast<quint64>(detail);
    const unsigned write = snapshot->ringWrite.load(std::memory_order_relaxed);
    const unsigned index = write
        % static_cast<unsigned>(snapshot->ring.size());
    snapshot->ring[index].store(packed, std::memory_order_release);
    snapshot->ringWrite.store(write + 1, std::memory_order_release);
}

void UiHealthMonitor::writeStallReport(const Snapshot &snapshot, quint64 stallEpoch, quint64 lagMs)
{
    char stackBuf[kStackSampleCapacity] = {};
    const size_t stackBytes =
        span::platform::sampleThreadStack(snapshot.guiStackTarget.get(), stackBuf, sizeof(stackBuf));
    const char *stackSection = stackBytes > 0 ? stackBuf : "gui.stack=unavailable\r\n";

    char report[kStallReportCapacity] = {};
    int used = std::snprintf(
        report, sizeof(report),
        "===== SpanTui UI stall =====\r\n"
        "stallEpoch=%llu lagMs=%llu pid=%lld guiTid=%llu watchdogTid=%llu\r\n"
        "transition.phase=%d transition.epoch=%llu visualCommit=%llu\r\n"
        "window.state=%d window.size=%dx%d\r\n"
        "terminal.sessions=%d "
        "input.bytes=%lld output.bytes=%lld\r\n"
        "monitor.queueDepth=%d monitor.gpuCounters=%d "
        "persist.queueDepth=%d\r\n"
        "%s"
        "dump=skipped-in-process\r\n",
        static_cast<unsigned long long>(stallEpoch), static_cast<unsigned long long>(lagMs),
        static_cast<long long>(QCoreApplication::applicationPid()),
        static_cast<unsigned long long>(snapshot.guiThreadId.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(currentThreadId()), snapshot.transitionPhase.load(std::memory_order_relaxed),
        static_cast<unsigned long long>(snapshot.transitionEpoch.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(snapshot.visualCommitRevision.load(std::memory_order_relaxed)),
        snapshot.windowState.load(std::memory_order_relaxed), snapshot.windowWidth.load(std::memory_order_relaxed),
        snapshot.windowHeight.load(std::memory_order_relaxed), snapshot.sessionCount.load(std::memory_order_relaxed),
        static_cast<long long>(snapshot.pendingInputBytes.load(std::memory_order_relaxed)),
        static_cast<long long>(snapshot.pendingOutputBytes.load(std::memory_order_relaxed)),
        snapshot.resourceSampleDepth.load(std::memory_order_relaxed),
        snapshot.resourceGpuCounterStatus.load(std::memory_order_relaxed),
        snapshot.persistenceQueueDepth.load(std::memory_order_relaxed), stackSection);
    if (used > 0 && static_cast<size_t>(used) < sizeof(report)) {
        const int appended =
            std::snprintf(report + used, sizeof(report) - static_cast<size_t>(used), "diagnosticRing:\r\n");
        if (appended > 0) {
            used += std::min<int>(appended, static_cast<int>(sizeof(report) - static_cast<size_t>(used) - 1));
        }
    }
    const unsigned write = snapshot.ringWrite.load(std::memory_order_acquire);
    const unsigned count = std::min(write,
        static_cast<unsigned>(snapshot.ring.size()));
    for (unsigned offset = 0; offset < count && used > 0
         && static_cast<size_t>(used) < sizeof(report); ++offset) {
        const unsigned absolute = write - count + offset;
        const quint64 packed = snapshot.ring[absolute % snapshot.ring.size()].load(
            std::memory_order_acquire);
        const int appended = std::snprintf(
            report + used, sizeof(report) - static_cast<size_t>(used),
            "  t=%llu event=%u detail=%u\r\n",
            static_cast<unsigned long long>(packed >> 24),
            static_cast<unsigned>((packed >> 16) & 0xffu),
            static_cast<unsigned>(packed & 0xffffu));
        if (appended <= 0) {
            break;
        }
        used += std::min<int>(appended,
            static_cast<int>(sizeof(report) - static_cast<size_t>(used) - 1));
    }
    writeAll(snapshot.logPath, std::ios::trunc, report, std::strlen(report));
}

void UiHealthMonitor::writeRecoveredRecord(const Snapshot &snapshot,
                                           quint64 stallEpoch, quint64 lagMs)
{
    char record[256] = {};
    const int length = std::snprintf(
        record, sizeof(record),
        "recovered stallEpoch=%llu originalLagMs=%llu at=%llu\r\n",
        static_cast<unsigned long long>(stallEpoch),
        static_cast<unsigned long long>(lagMs),
        static_cast<unsigned long long>(monotonicMilliseconds()));
    if (length > 0) {
        writeAll(snapshot.logPath, std::ios::app, record,
                 static_cast<size_t>(std::min<int>(length, static_cast<int>(sizeof(record) - 1))));
    }
}

void UiHealthMonitor::watchdogLoop(const std::shared_ptr<Snapshot> &snapshot)
{
    if (!snapshot) {
        return;
    }
    bool stalled = false;
    quint64 stallEpoch = 0;
    quint64 stallSerial = 0;
    quint64 stallLag = 0;
    while (!snapshot->stopping.load(std::memory_order_acquire)) {
        {
            std::unique_lock lock(snapshot->wakeMutex);
            if (snapshot->paused.load(std::memory_order_acquire)) {
                stalled = false;
                snapshot->wake.wait(lock, [&snapshot]() {
                    return snapshot->stopping.load(std::memory_order_acquire)
                        || !snapshot->paused.load(std::memory_order_acquire);
                });
                continue;
            }
            const int pollMs = snapshot->watchdogPollMs.load(std::memory_order_relaxed);
            const unsigned pollEpoch = snapshot->watchdogPollEpoch.load(std::memory_order_relaxed);
            snapshot->wake.wait_for(lock, std::chrono::milliseconds(pollMs), [&snapshot, pollEpoch]() {
                return snapshot->stopping.load(std::memory_order_acquire)
                    || snapshot->paused.load(std::memory_order_acquire)
                    || snapshot->watchdogPollEpoch.load(std::memory_order_acquire) != pollEpoch;
            });
        }
        if (snapshot->stopping.load(std::memory_order_acquire) || snapshot->paused.load(std::memory_order_acquire)) {
            continue;
        }
        const quint64 now = monotonicMilliseconds();
        const quint64 heartbeat = snapshot->lastHeartbeatMs.load(
            std::memory_order_acquire);
        const quint64 serial = snapshot->heartbeatSerial.load(
            std::memory_order_acquire);
        const quint64 lag = now >= heartbeat ? now - heartbeat : 0;
        const quint64 threshold = static_cast<quint64>(snapshot->stallThresholdMs)
            + static_cast<quint64>(snapshot->heartbeatSlackMs.load(std::memory_order_acquire));
        if (!stalled && heartbeat != 0 && lag >= threshold) {
            stalled = true;
            stallSerial = serial;
            stallLag = lag;
            writeStallReport(*snapshot, ++stallEpoch, lag);
        } else if (stalled && serial != stallSerial) {
            writeRecoveredRecord(*snapshot, stallEpoch, stallLag);
            stalled = false;
        }
    }
}

UiHealthMonitor::UiHealthMonitor(span::application::WindowTransitionCoordinator *transition,
                                 span::terminal::TerminalManager *terminals, ResourceMonitor *resources,
                                 span::application::SettingsStore *settings, QQuickWindow *window,
                                 const QString &diagnosticDirectory, int stallThresholdMs, QObject *parent)
    : QObject(parent),
      m_transition(transition),
      m_terminals(terminals),
      m_resources(resources),
      m_settings(settings),
      m_window(window),
      m_snapshot(std::make_shared<Snapshot>())
{
    m_snapshot->stallThresholdMs = std::max(kHeartbeatMs, stallThresholdMs);
    m_snapshot->guiStackTarget = span::platform::captureCurrentThreadStackTarget();
    const QString directory =
        diagnosticDirectory.isEmpty() ? span::core::ProductPaths::hangDiagnosticDirectory() : diagnosticDirectory;
    QDir().mkpath(directory);
    m_snapshot->logPath = QDir(directory).filePath(QStringLiteral("hang-latest.log")).toStdU16String();
    m_heartbeatTimer.setInterval(kHeartbeatMs);
    m_heartbeatTimer.setTimerType(Qt::CoarseTimer);
    connect(&m_heartbeatTimer, &QTimer::timeout,
            this, &UiHealthMonitor::pulse);
    if (m_transition) {
        connect(m_transition, &span::application::WindowTransitionCoordinator::phaseChanged, this,
                &UiHealthMonitor::applyHeartbeatInterval);
    }
    if (m_resources) {
        connect(m_resources, &ResourceMonitor::idleChanged, this, &UiHealthMonitor::applyHeartbeatInterval);
    }
    applyHeartbeatInterval();
}

void UiHealthMonitor::setIdle(bool idle)
{
    if (m_idle == idle) {
        return;
    }
    m_idle = idle;
    applyHeartbeatInterval();
}

void UiHealthMonitor::applyHeartbeatInterval()
{
    const bool minimized =
        m_transition && m_transition->phase() == span::application::WindowTransitionCoordinator::Minimized;
    const bool wasPaused = m_snapshot->paused.load(std::memory_order_acquire);
    if (minimized) {
        m_heartbeatTimer.stop();
        if (!wasPaused) {
            {
                const std::lock_guard lock(m_snapshot->wakeMutex);
                m_snapshot->paused.store(true, std::memory_order_release);
                m_snapshot->watchdogPollEpoch.fetch_add(1, std::memory_order_release);
            }
            m_snapshot->wake.notify_one();
        }
        return;
    }
    const bool idle = m_idle || (m_resources && m_resources->idle());
    const int interval = idle ? kHeartbeatMs * kIdleBackoff : kHeartbeatMs;
    const int pollMs = idle ? std::min(kWatchdogPollMs * kIdleBackoff, m_snapshot->stallThresholdMs) : kWatchdogPollMs;
    const bool pollChanged = m_snapshot->watchdogPollMs.load(std::memory_order_acquire) != pollMs;
    if (!wasPaused && m_heartbeatTimer.interval() == interval && !pollChanged) {
        return;
    }
    if (idle) {
        // Widen slack before slowing pulse; narrow only after a fresh pulse.
        m_snapshot->heartbeatSlackMs.store(interval - kHeartbeatMs, std::memory_order_release);
    }
    if (m_started.load(std::memory_order_acquire) && (wasPaused || !idle)) {
        pulse();
    }
    m_heartbeatTimer.setInterval(interval);
    if (wasPaused && m_started.load(std::memory_order_acquire)) {
        m_heartbeatTimer.start();
    }
    if (!idle) {
        m_snapshot->heartbeatSlackMs.store(0, std::memory_order_release);
    }
    if (wasPaused || pollChanged) {
        {
            const std::lock_guard lock(m_snapshot->wakeMutex);
            m_snapshot->paused.store(false, std::memory_order_release);
            m_snapshot->watchdogPollMs.store(pollMs, std::memory_order_release);
            m_snapshot->watchdogPollEpoch.fetch_add(1, std::memory_order_release);
        }
        if (wasPaused || !idle) {
            m_snapshot->wake.notify_one();
        }
    }
}

UiHealthMonitor::~UiHealthMonitor()
{
    m_heartbeatTimer.stop();
    const auto snapshot = m_snapshot;
    if (!snapshot) {
        return;
    }
    {
        const std::lock_guard lock(snapshot->wakeMutex);
        snapshot->stopping.store(true, std::memory_order_release);
    }
    snapshot->wake.notify_one();
}

void UiHealthMonitor::start()
{
    bool expected = false;
    if (!m_started.compare_exchange_strong(expected, true)) {
        return;
    }
    pulse();
    if (!m_snapshot->paused.load(std::memory_order_acquire)) {
        m_heartbeatTimer.start();
    }
    const auto snapshot = m_snapshot;
    // Detach watchdog at creation, never in destructor (avoids Windows shutdown race);
    // shared_ptr<Snapshot> keeps teardown UAF-free without joining.
    std::thread([snapshot]() { UiHealthMonitor::watchdogLoop(snapshot); }).detach();
}

void UiHealthMonitor::pulse()
{
    Snapshot *snapshot = m_snapshot.get();
    if (!snapshot) {
        return;
    }
    snapshot->guiThreadId.store(currentThreadId(), std::memory_order_relaxed);
    if (m_transition) {
        snapshot->transitionPhase.store(static_cast<int>(m_transition->phase()),
                                        std::memory_order_relaxed);
        snapshot->transitionEpoch.store(m_transition->epoch(),
                                        std::memory_order_relaxed);
        snapshot->visualCommitRevision.store(m_transition->commitRevision(),
                                             std::memory_order_relaxed);
    }
    if (m_window) {
        snapshot->windowState.store(static_cast<int>(m_window->windowStates()),
                                    std::memory_order_relaxed);
        snapshot->windowWidth.store(m_window->width(),
                                    std::memory_order_relaxed);
        snapshot->windowHeight.store(m_window->height(),
                                     std::memory_order_relaxed);
    }
    if (m_terminals) {
        int sessionCount = 0;
        qint64 inputBytes = 0;
        qint64 outputBytes = 0;
        m_terminals->forEachSession([&](span::terminal::TerminalSession *session) {
            if (!session) {
                return;
            }
            ++sessionCount;
            inputBytes += session->pendingInputBytes();
            outputBytes += session->pendingOutputBytes();
        });
        snapshot->sessionCount.store(sessionCount, std::memory_order_relaxed);
        snapshot->pendingInputBytes.store(inputBytes,
                                          std::memory_order_relaxed);
        snapshot->pendingOutputBytes.store(outputBytes,
                                           std::memory_order_relaxed);
    }

    snapshot->resourceSampleDepth.store(
        m_resources && m_resources->samplingInProgress() ? 1 : 0,
        std::memory_order_relaxed);
    snapshot->resourceGpuCounterStatus.store(m_resources ? m_resources->gpuCounterStatus() : 0,
                                             std::memory_order_relaxed);
    snapshot->persistenceQueueDepth.store(m_settings ? m_settings->persistenceQueueDepth() : 0,
                                          std::memory_order_relaxed);
    recordRing(snapshot, 1, static_cast<quint16>(snapshot->transitionPhase.load(
                          std::memory_order_relaxed)));
    snapshot->lastHeartbeatMs.store(monotonicMilliseconds(),
                                    std::memory_order_release);
    snapshot->heartbeatSerial.fetch_add(1, std::memory_order_release);
}

}
