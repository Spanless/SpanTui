#include "monitoring/resource_monitor.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSignalSpy>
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

} // namespace

class ResourceMonitorTest final : public QObject {
    Q_OBJECT

private slots:
    void destroyingMonitorWhileSampleIsInFlightIsSafe();
    void providerFailureIsReportedAndSamplingContinues();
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

namespace spantui::test {
std::unique_ptr<QObject> createResourceMonitorTest()
{
    return std::make_unique<ResourceMonitorTest>();
}
} // namespace spantui::test

#include "resource_monitor_test.moc"
