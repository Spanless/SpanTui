#include "monitoring/gpu_engine_metrics.h"
#include "monitoring/platform_resource_sampler.h"
#include "monitoring/resource_monitor.h"
#include "remote/remote_system_monitor.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSet>
#include <QSignalSpy>
#include <QStringList>
#include <QTest>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace {

QVector<ResourceSampleProvider::SessionTarget> noSessions()
{
    return {};
}

class ThrowingResourceSampleProvider final : public ResourceSampleProvider {
public:
    Result sample(const QVector<SessionTarget> &, const QHash<QString, SessionSample> &, qint64) override
    {
        ++calls;
        throw std::runtime_error("sampler failed");
    }

    std::atomic_int calls{0};
};

class GatedResourceSampleProvider final : public ResourceSampleProvider {
public:
    Result sample(const QVector<SessionTarget> &, const QHash<QString, SessionSample> &, qint64) override
    {
        {
            std::lock_guard lock(m_mutex);
            m_entered = true;
        }
        m_changed.notify_all();
        {
            std::unique_lock lock(m_mutex);
            m_changed.wait(lock, [this]() { return m_release; });
        }
        {
            std::lock_guard lock(m_mutex);
            m_finished = true;
        }
        m_changed.notify_all();
        return {};
    }

    bool waitEntered(int timeoutMs = 2000)
    {
        std::unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this]() { return m_entered; });
    }

    void release()
    {
        {
            std::lock_guard lock(m_mutex);
            m_release = true;
        }
        m_changed.notify_all();
    }

    bool waitFinished(int timeoutMs = 2000)
    {
        std::unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this]() { return m_finished; });
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    bool m_entered = false;
    bool m_release = false;
    bool m_finished = false;
};

class RecordingResourceSampleProvider final : public ResourceSampleProvider {
public:
    void setGpuSamplingEnabled(bool enabled) override
    {
        std::lock_guard lock(m_mutex);
        m_gpuEnabled = enabled;
    }

    void setSessionCpuPercent(const QString &id, double cpuPercent)
    {
        std::lock_guard lock(m_mutex);
        m_cpuBySession.insert(id, cpuPercent);
    }

    void setNextSampledAtMs(qint64 sampledAtMs)
    {
        std::lock_guard lock(m_mutex);
        m_nextSampledAtMs = sampledAtMs;
    }

    Result sample(const QVector<SessionTarget> &targets, const QHash<QString, SessionSample> &, qint64) override
    {
        QHash<QString, double> cpuBySession;
        qint64 sampledAtMs = 0;
        bool gpuEnabled = false;
        {
            std::lock_guard lock(m_mutex);
            cpuBySession = m_cpuBySession;
            sampledAtMs = m_nextSampledAtMs;
            gpuEnabled = m_gpuEnabled;
        }
        Result result;
        QStringList ids;
        ids.reserve(targets.size());
        for (const SessionTarget &target : targets) {
            ids.append(target.id);
            SessionSample s;
            s.valid = true;
            s.cpuPercent = cpuBySession.value(target.id, 0.0);
            s.workingSetBytes = 1024;
            s.sampledAtMs = sampledAtMs;
            result.sessions.insert(target.id, s);
        }
        ids.sort();
        {
            std::lock_guard lock(m_mutex);
            m_lastTargetIds = ids;
            m_lastGpuEnabled = gpuEnabled;
            ++m_calls;
        }
        result.gpuCounterStatus = gpuEnabled ? GpuCounterStatus::Ready : GpuCounterStatus::NotInitialized;
        return result;
    }

    int calls() const
    {
        std::lock_guard lock(m_mutex);
        return m_calls;
    }

    QStringList lastTargetIds() const
    {
        std::lock_guard lock(m_mutex);
        return m_lastTargetIds;
    }

    bool lastGpuEnabled() const
    {
        std::lock_guard lock(m_mutex);
        return m_lastGpuEnabled;
    }

private:
    mutable std::mutex m_mutex;
    bool m_gpuEnabled = false;
    bool m_lastGpuEnabled = false;
    int m_calls = 0;
    QStringList m_lastTargetIds;
    QHash<QString, double> m_cpuBySession;
    qint64 m_nextSampledAtMs = 0;
};

QVector<ResourceSampleProvider::SessionTarget> twoRunningSessions()
{
    return {
        {QStringLiteral("s1"), 101, {101}, true},
        {QStringLiteral("s2"), 202, {202}, true},
    };
}

} // namespace

class ResourceMonitorTest final : public QObject {
    Q_OBJECT

private slots:
    void destroyingMonitorWhileSampleIsInFlightIsSafe();
    void providerFailureIsReportedAndSamplingContinues();
    void gpuSamplingDisabledByDefaultAndOptInForwarded();
    void scopedConsumersLimitSampledSessions();
    void focusSwitchPreservesCachedSamplesAndRefreshesWhenStale();
    void pausingStopsPollingAndResumesOnUnpause();
    void remoteSystemMonitorIdlePauseAndDiskScript();
};

void ResourceMonitorTest::destroyingMonitorWhileSampleIsInFlightIsSafe()
{
    const auto provider = std::make_shared<GatedResourceSampleProvider>();
    auto monitor = std::make_unique<ResourceMonitor>(noSessions, nullptr, provider);
    monitor->setActive(true);
    QVERIFY(provider->waitEntered());

    QElapsedTimer timer;
    timer.start();
    monitor.reset();
    QVERIFY2(timer.elapsed() < 100,
             qPrintable(QStringLiteral("ResourceMonitor destruction blocked for %1 ms").arg(timer.elapsed())));

    provider->release();
    QVERIFY(provider->waitFinished());
    QCoreApplication::processEvents();
}

void ResourceMonitorTest::providerFailureIsReportedAndSamplingContinues()
{
    const auto provider = std::make_shared<ThrowingResourceSampleProvider>();
    ResourceMonitor monitor(noSessions, nullptr, provider);
    QSignalSpy samples(&monitor, &ResourceMonitor::metricsChanged);
    monitor.setActive(true);
    QTRY_COMPARE(samples.count(), 1);
    QCOMPARE(monitor.gpuCounterStatus(), int(ResourceSampleProvider::GpuCounterStatus::ProviderFailed));
    QVERIFY(!monitor.samplingInProgress());

    monitor.setIdle(true);
    monitor.setIdle(false);
    QTRY_COMPARE(samples.count(), 2);
    QCOMPARE(provider->calls.load(), 2);
}

void ResourceMonitorTest::gpuSamplingDisabledByDefaultAndOptInForwarded()
{
    QCOMPARE(parseGpuEnginePid(u"pid_42_luid_0x0_eng_0_engtype_3D"), quint32(42));
    QCOMPARE(parseGpuEnginePid(u"PID_9001_engtype_Copy"), quint32(9001));
    QCOMPARE(parseGpuEnginePid(u"engtype_3D"), quint32(0));
    QCOMPARE(parseGpuEnginePid(u"pid_99999999999999999"), quint32(0));

    const auto provider = std::make_shared<RecordingResourceSampleProvider>();
    ResourceMonitor monitor(noSessions, nullptr, provider);
    QSignalSpy samples(&monitor, &ResourceMonitor::metricsChanged);
    QVERIFY(!monitor.gpuSamplingEnabled());

    monitor.setActive(true);
    QTRY_COMPARE(samples.count(), 1);
    QVERIFY(!provider->lastGpuEnabled());
    QCOMPARE(monitor.gpuCounterStatus(), int(ResourceSampleProvider::GpuCounterStatus::NotInitialized));

    monitor.setGpuSamplingEnabled(true);
    QVERIFY(monitor.gpuSamplingEnabled());
    QTRY_COMPARE(samples.count(), 2);
    QVERIFY(provider->lastGpuEnabled());
    QCOMPARE(monitor.gpuCounterStatus(), int(ResourceSampleProvider::GpuCounterStatus::Ready));

    monitor.setGpuSamplingEnabled(false);
    QVERIFY(!monitor.gpuSamplingEnabled());
    QTRY_COMPARE(samples.count(), 3);
    QVERIFY(!provider->lastGpuEnabled());
    QCOMPARE(monitor.gpuCounterStatus(), int(ResourceSampleProvider::GpuCounterStatus::NotInitialized));
}

void ResourceMonitorTest::scopedConsumersLimitSampledSessions()
{
    const auto provider = std::make_shared<RecordingResourceSampleProvider>();
    ResourceMonitor monitor(twoRunningSessions, nullptr, provider);
    QSignalSpy samples(&monitor, &ResourceMonitor::metricsChanged);

    QObject c1;
    QObject c2;
    QObject c3;

    monitor.setConsumerVisible(&c1, true, QStringLiteral("s1"));
    QCOMPARE(monitor.consumedSessionIds(), QSet<QString>{QStringLiteral("s1")});
    QTRY_COMPARE(samples.count(), 1);
    QCOMPARE(provider->lastTargetIds(), QStringList{QStringLiteral("s1")});

    monitor.setConsumerVisible(&c2, true, QStringLiteral("s2"));
    QCOMPARE(monitor.consumedSessionIds(), (QSet<QString>{QStringLiteral("s1"), QStringLiteral("s2")}));
    QTRY_COMPARE(samples.count(), 2);
    QCOMPARE(provider->lastTargetIds(), (QStringList{QStringLiteral("s1"), QStringLiteral("s2")}));

    monitor.setConsumerVisible(&c1, false);
    QCOMPARE(monitor.consumedSessionIds(), QSet<QString>{QStringLiteral("s2")});

    monitor.setConsumerVisible(&c3, true);
    QVERIFY(monitor.consumedSessionIds().isEmpty());
    QTRY_COMPARE(samples.count(), 3);
    QCOMPARE(provider->lastTargetIds(), (QStringList{QStringLiteral("s1"), QStringLiteral("s2")}));

    monitor.setConsumerVisible(&c2, false);
    monitor.setConsumerVisible(&c3, false);
    QVERIFY(!monitor.active());
}

void ResourceMonitorTest::focusSwitchPreservesCachedSamplesAndRefreshesWhenStale()
{
    const auto provider = std::make_shared<RecordingResourceSampleProvider>();
    provider->setSessionCpuPercent(QStringLiteral("s1"), 37.5);
    provider->setSessionCpuPercent(QStringLiteral("s2"), 18.0);
    std::mutex targetsMutex;
    QVector<ResourceSampleProvider::SessionTarget> liveTargets = twoRunningSessions();
    ResourceMonitor monitor(
        [&targetsMutex, &liveTargets]() {
            std::lock_guard lock(targetsMutex);
            return liveTargets;
        },
        nullptr, provider);
    monitor.setIntervalSeconds(60);
    QSignalSpy samples(&monitor, &ResourceMonitor::metricsChanged);

    QObject strip;
    monitor.setConsumerVisible(&strip, true, QStringLiteral("s1"));
    QTRY_COMPARE(samples.count(), 1);
    QCOMPARE(provider->lastTargetIds(), QStringList{QStringLiteral("s1")});
    QCOMPARE(monitor.sessionMetrics(QStringLiteral("s1")).value(QStringLiteral("cpuPercent")).toDouble(), 37.5);

    const qint64 staleTimestamp = ResourceSampleProvider::monotonicNowMs() - monitor.effectiveIntervalMs() - 100;
    provider->setNextSampledAtMs(staleTimestamp);
    monitor.setConsumerVisible(&strip, true, QStringLiteral("s2"));
    QTRY_COMPARE(samples.count(), 2);
    QCOMPARE(provider->lastTargetIds(), QStringList{QStringLiteral("s2")});
    QCOMPARE(monitor.sessionMetrics(QStringLiteral("s1")).value(QStringLiteral("cpuPercent")).toDouble(), 37.5);
    QCOMPARE(monitor.sessionMetrics(QStringLiteral("s2")).value(QStringLiteral("cpuPercent")).toDouble(), 18.0);

    provider->setNextSampledAtMs(0);
    monitor.setConsumerVisible(&strip, true, QStringLiteral("s1"));
    QVERIFY(!monitor.samplingInProgress());
    QCoreApplication::processEvents();
    QCOMPARE(provider->calls(), 2);
    QCOMPARE(monitor.sessionMetrics(QStringLiteral("s1")).value(QStringLiteral("cpuPercent")).toDouble(), 37.5);

    monitor.setConsumerVisible(&strip, true, QStringLiteral("s2"));
    QTRY_COMPARE(samples.count(), 3);
    QCOMPARE(provider->lastTargetIds(), QStringList{QStringLiteral("s2")});

    {
        std::lock_guard lock(targetsMutex);
        liveTargets = {{QStringLiteral("s2"), 202, {202}, true}};
    }
    monitor.setIdle(true);
    monitor.setIdle(false);
    QTRY_COMPARE(samples.count(), 4);
    QVERIFY(monitor.sessionMetrics(QStringLiteral("s1")).isEmpty());
    QCOMPARE(monitor.sessionMetrics(QStringLiteral("s2")).value(QStringLiteral("cpuPercent")).toDouble(), 18.0);

    const quint32 selfPid = quint32(QCoreApplication::applicationPid());
    const QVector<ResourceSampleProvider::SessionTarget> selfTarget{
        {QStringLiteral("self"), selfPid, {selfPid}, true},
    };
    const auto platformProvider = createPlatformResourceSampleProvider();
    const qint64 nowMs = ResourceSampleProvider::monotonicNowMs();
    ResourceSampleProvider::SessionSample recentPrevious;
    recentPrevious.valid = true;
    recentPrevious.cpuPercent = 42.0;
    recentPrevious.sampledAtMs = nowMs;
    recentPrevious.lastCpuByPid.insert(selfPid, 100);
    const ResourceSampleProvider::Result subQuantum =
        platformProvider->sample(selfTarget, {{QStringLiteral("self"), recentPrevious}}, 10);
    QVERIFY(subQuantum.sessions.contains(QStringLiteral("self")));
    const ResourceSampleProvider::SessionSample &kept = subQuantum.sessions.constFind(QStringLiteral("self")).value();
    QVERIFY(kept.valid);
    QCOMPARE(kept.cpuPercent, 42.0);
    QCOMPARE(kept.sampledAtMs, recentPrevious.sampledAtMs);
    QCOMPARE(kept.lastCpuByPid, recentPrevious.lastCpuByPid);

    ResourceSampleProvider::SessionSample stalePrevious = recentPrevious;
    stalePrevious.sampledAtMs = nowMs - 1000;
    const ResourceSampleProvider::Result matured =
        platformProvider->sample(selfTarget, {{QStringLiteral("self"), stalePrevious}}, 10);
    const ResourceSampleProvider::SessionSample &updated = matured.sessions.constFind(QStringLiteral("self")).value();
    QVERIFY(updated.valid);
    QVERIFY(updated.sampledAtMs >= nowMs);
    QVERIFY(updated.lastCpuByPid.contains(selfPid));
}

void ResourceMonitorTest::pausingStopsPollingAndResumesOnUnpause()
{
    const auto provider = std::make_shared<RecordingResourceSampleProvider>();
    ResourceMonitor monitor(twoRunningSessions, nullptr, provider);
    QSignalSpy samples(&monitor, &ResourceMonitor::metricsChanged);
    QSignalSpy pausedSpy(&monitor, &ResourceMonitor::pausedChanged);

    QObject consumer;
    monitor.setConsumerVisible(&consumer, true, QStringLiteral("s1"));
    QTRY_COMPARE(samples.count(), 1);
    QCOMPARE(provider->calls(), 1);

    monitor.setPaused(true);
    QVERIFY(monitor.paused());
    QVERIFY(!monitor.active());
    QCOMPARE(pausedSpy.count(), 1);

    monitor.setIdle(true);
    monitor.setIdle(false);
    QCoreApplication::processEvents();
    QCOMPARE(provider->calls(), 1);

    monitor.setPaused(false);
    QVERIFY(!monitor.paused());
    QVERIFY(monitor.active());
    QCOMPARE(pausedSpy.count(), 2);
    QTRY_COMPARE(samples.count(), 2);
    QCOMPARE(provider->calls(), 2);
}

void ResourceMonitorTest::remoteSystemMonitorIdlePauseAndDiskScript()
{
    const QString fullScript = span::remote::remoteSystemSampleScript(true);
    const QString fastScript = span::remote::remoteSystemSampleScript(false);
    QVERIFY(fullScript.contains(QStringLiteral("df -Pk /")));
    QVERIFY(!fastScript.contains(QStringLiteral("df -Pk /")));

    const QByteArray fullPayload("cpu  100 10 20 300 40 0 5 0 0 0\n"
                                 "MemTotal:       1000 kB\n"
                                 "MemAvailable:    400 kB\n"
                                 "net     lo: 999 0 0 0 0 0 0 0 999 0 0 0 0 0 0 0\n"
                                 "net   eth0: 1200 1 0 0 0 0 0 0 3400 2 0 0 0 0 0 0\n"
                                 "load 0.50 0.25 0.10 1/120 42\n"
                                 "df /dev/sda1 2000 500 1500 25% /\n");
    const auto parsedFull = span::remote::parseRemoteSystemSample(fullPayload);
    QVERIFY(parsedFull.has_value());
    QCOMPARE(parsedFull->cpuTotal, quint64(475));
    QCOMPARE(parsedFull->cpuIdle, quint64(340));
    QCOMPARE(parsedFull->memoryTotalBytes, qint64(1000 * 1024));
    QCOMPARE(parsedFull->memoryAvailableBytes, qint64(400 * 1024));
    QCOMPARE(parsedFull->rxBytes, qint64(1200));
    QCOMPARE(parsedFull->txBytes, qint64(3400));
    QCOMPARE(parsedFull->loadAverage, QStringLiteral("0.50 0.25 0.10"));
    QCOMPARE(parsedFull->diskTotalBytes, qint64(2000 * 1024));
    QCOMPARE(parsedFull->diskUsedBytes, qint64(500 * 1024));

    const QByteArray noDiskPayload("cpu  100 10 20 300 40 0 5 0 0 0\n"
                                   "MemTotal:       1000 kB\n"
                                   "MemAvailable:    400 kB\n"
                                   "load 0.50 0.25 0.10 1/120 42\n");
    const auto parsedNoDisk = span::remote::parseRemoteSystemSample(noDiskPayload);
    QVERIFY(parsedNoDisk.has_value());
    QCOMPARE(parsedNoDisk->diskTotalBytes, qint64(-1));
    QCOMPARE(parsedNoDisk->diskUsedBytes, qint64(-1));

    span::remote::RemoteSystemMonitor remote(nullptr);
    QCOMPARE(remote.effectiveIntervalMs(), 3000);
    QVERIFY(!remote.idle());
    QVERIFY(!remote.paused());
    QVERIFY(!remote.active());

    remote.setIdle(true);
    QVERIFY(remote.idle());
    QCOMPARE(remote.effectiveIntervalMs(), 15000);

    remote.setInterval(2000);
    QCOMPARE(remote.effectiveIntervalMs(), 10000);
    remote.setIdle(false);
    QCOMPARE(remote.effectiveIntervalMs(), 2000);

    QObject consumer;
    remote.setConsumerVisible(&consumer, true);
    QVERIFY(remote.active());

    remote.setPaused(true);
    QVERIFY(remote.paused());
    QVERIFY(!remote.active());

    remote.setPaused(false);
    QVERIFY(!remote.paused());
    QVERIFY(remote.active());

    remote.setConsumerVisible(&consumer, false);
    QVERIFY(!remote.active());
}

namespace spantui::test {
std::unique_ptr<QObject> createResourceMonitorTest()
{
    return std::make_unique<ResourceMonitorTest>();
}
} // namespace spantui::test

#include "resource_monitor_test.moc"
