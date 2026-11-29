#include "monitoring/resource_monitor.h"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>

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
    Result sample(const QVector<SessionTarget> &,
                  const QHash<QString, SessionSample> &,
                  qint64) override
    {
        ++calls;
        throw std::runtime_error("sampler failed");
    }

    std::atomic_int calls{0};
};

class RecordingResourceSampleProvider final : public ResourceSampleProvider {
public:
    Result sample(const QVector<SessionTarget> &targets, const QHash<QString, SessionSample> &, qint64) override
    {
        const std::lock_guard lock(mutex);
        seen = targets;
        ++calls;
        return {};
    }

    QVector<SessionTarget> lastTargets()
    {
        const std::lock_guard lock(mutex);
        return seen;
    }

    std::atomic_int calls{0};

private:
    std::mutex mutex;
    QVector<SessionTarget> seen;
};

class CountingResourceSampleProvider final : public ResourceSampleProvider {
public:
    Result sample(const QVector<SessionTarget> &, const QHash<QString, SessionSample> &, qint64) override
    {
        ++calls;
        return {};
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
        Result result = m_result;
        {
            std::lock_guard lock(m_mutex);
            m_finished = true;
        }
        m_changed.notify_all();
        return result;
    }

    void setResult(Result result) { m_result = std::move(result); }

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
    Result m_result;
    bool m_entered = false;
    bool m_release = false;
    bool m_finished = false;
};

} // namespace

class ResourceMonitorTest final : public QObject {
    Q_OBJECT

private slots:
    void sessionTargetsComeFromTheSourceEachRound();
    void providerFailureIsReportedAndSamplingContinues();
    void inactiveMonitorDoesNotSample();
    void visibleConsumersDriveActivation();
    void inFlightSampleCompletesAfterDeactivation();
    void destroyingMonitorWhileSampleIsInFlightIsSafe();
};

void ResourceMonitorTest::sessionTargetsComeFromTheSourceEachRound()
{
    const auto provider = std::make_shared<RecordingResourceSampleProvider>();
    int asked = 0;
    ResourceMonitor monitor(
        [&asked] {
            ++asked;
            ResourceSampleProvider::SessionTarget target;
            target.id = QStringLiteral("a");
            target.rootPid = 4242;
            target.jobPids = {4243};
            target.running = true;
            return QVector<ResourceSampleProvider::SessionTarget>{target};
        },
        nullptr, provider);
    monitor.setActive(true);
    QTRY_COMPARE(provider->calls.load(), 1);
    QCOMPARE(asked, 1);
    const QVector<ResourceSampleProvider::SessionTarget> targets = provider->lastTargets();
    QCOMPARE(targets.size(), 1);
    QCOMPARE(targets.first().id, QStringLiteral("a"));
    QCOMPARE(targets.first().rootPid, quint32(4242));
    QCOMPARE(targets.first().jobPids, QList<quint32>{4243});
    QVERIFY(targets.first().running);

    // Waking resamples at once, and the source is asked again.
    QTRY_VERIFY(!monitor.samplingInProgress());
    monitor.setIdle(true);
    monitor.setIdle(false);
    QTRY_COMPARE(provider->calls.load(), 2);
    QCOMPARE(asked, 2);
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

    // A failed sample must not leave the single-in-flight guard set.
    monitor.setIdle(true);
    monitor.setIdle(false);
    QTRY_COMPARE(samples.count(), 2);
    QCOMPARE(provider->calls.load(), 2);
}

void ResourceMonitorTest::inactiveMonitorDoesNotSample()
{
    const auto provider = std::make_shared<CountingResourceSampleProvider>();
    ResourceMonitor monitor(noSessions, nullptr, provider);
    monitor.setIntervalSeconds(1);
    QVERIFY(!monitor.active());
    // Neither construction, the interval tick nor waking from idle samples.
    monitor.setIdle(true);
    monitor.setIdle(false);
    QTest::qWait(1300);
    QCOMPARE(provider->calls.load(), 0);

    // Activation samples at once; deactivation stops the ticks.
    monitor.setActive(true);
    QTRY_COMPARE_WITH_TIMEOUT(provider->calls.load(), 1, 1000);
    QTRY_VERIFY(!monitor.samplingInProgress());
    monitor.setActive(false);
    const int calls = provider->calls.load();
    QTest::qWait(1300);
    QCOMPARE(provider->calls.load(), calls);
}

void ResourceMonitorTest::visibleConsumersDriveActivation()
{
    const auto provider = std::make_shared<CountingResourceSampleProvider>();
    ResourceMonitor monitor(noSessions, nullptr, provider);
    QObject first;
    auto *second = new QObject;

    monitor.setConsumerVisible(&first, false);
    QVERIFY(!monitor.active());
    monitor.setConsumerVisible(&first, true);
    monitor.setConsumerVisible(second, true);
    QVERIFY(monitor.active());
    QTRY_COMPARE(provider->calls.load(), 1);

    // Active while any consumer is visible; a destroyed one stops counting.
    monitor.setConsumerVisible(&first, false);
    QVERIFY(monitor.active());
    delete second;
    QVERIFY(!monitor.active());

    // Visibility is a set per consumer, not a reference count.
    monitor.setConsumerVisible(&first, true);
    monitor.setConsumerVisible(&first, true);
    monitor.setConsumerVisible(&first, false);
    QVERIFY(!monitor.active());
}

void ResourceMonitorTest::inFlightSampleCompletesAfterDeactivation()
{
    const auto provider = std::make_shared<GatedResourceSampleProvider>();
    ResourceSampleProvider::Result expected;
    expected.cpuPercent = 37.5;
    expected.gpuPercent = 12.5;
    expected.gpuCounterStatus = ResourceSampleProvider::GpuCounterStatus::Ready;
    provider->setResult(expected);

    ResourceMonitor monitor(noSessions, nullptr, provider);
    // Only the periodic refresh timer should exist; completion is event-driven.
    QCOMPARE(monitor.findChildren<QTimer *>().size(), 1);
    QSignalSpy samples(&monitor, &ResourceMonitor::metricsChanged);

    monitor.setActive(true);
    QVERIFY(provider->waitEntered());
    QVERIFY(monitor.samplingInProgress());

    // Deactivating stops the periodic timer, yet the in-flight sample still lands.
    monitor.setActive(false);
    provider->release();

    QTRY_COMPARE(samples.count(), 1);
    QVERIFY(!monitor.samplingInProgress());
    QCOMPARE(monitor.cpuPercent(), 37.5);
    QCOMPARE(monitor.gpuPercent(), 12.5);
    QCOMPARE(monitor.gpuCounterStatus(), int(ResourceSampleProvider::GpuCounterStatus::Ready));
}

void ResourceMonitorTest::destroyingMonitorWhileSampleIsInFlightIsSafe()
{
    const auto provider = std::make_shared<GatedResourceSampleProvider>();
    auto monitor = std::make_unique<ResourceMonitor>(noSessions, nullptr, provider);
    monitor->setActive(true);
    QVERIFY(provider->waitEntered());

    monitor.reset();
    provider->release();
    QVERIFY(provider->waitFinished());
    QCoreApplication::processEvents();
}

QTEST_MAIN(ResourceMonitorTest)
#include "resource_monitor_test.moc"
