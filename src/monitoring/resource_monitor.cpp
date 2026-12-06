#include "monitoring/resource_monitor.h"

#include "monitoring/platform_resource_sampler.h"

#include <QMetaObject>
#include <QTimer>

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace {

constexpr int kMinIntervalSeconds = 1;
constexpr int kMaxIntervalSeconds = 60;
constexpr int kIdleIntervalMultiplier = 5;
constexpr int kMillisecondsPerSecond = 1000;
constexpr qint64 kMonotonicEpochOffsetMs = 3'600'000;

} // namespace

qint64 ResourceSampleProvider::monotonicNowMs()
{
    static const QElapsedTimer clock = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    return kMonotonicEpochOffsetMs + clock.elapsed();
}

struct ResourceMonitor::CallbackState {
    std::mutex ownerMutex;
    ResourceMonitor *owner = nullptr;
    std::shared_ptr<const ResourceSampleProvider::Result> completed;
};

struct ResourceMonitor::SampleLane {
    std::mutex mutex;
    std::condition_variable changed;
    std::shared_ptr<ResourceSampleProvider> provider;
    std::shared_ptr<CallbackState> callbackState;
    QVector<ResourceSampleProvider::SessionTarget> targets;
    QHash<QString, ResourceSampleProvider::SessionSample> previousSessions;
    qint64 elapsedMs = 0;
    bool gpuSamplingEnabled = false;
    bool hasRequest = false;
    bool stop = false;
};

ResourceMonitor::ResourceMonitor(SessionTargetSource targetSource, QObject *parent,
                                 std::shared_ptr<ResourceSampleProvider> sampleProvider)
    : QObject(parent),
      m_targetSource(std::move(targetSource)),
      m_timer(new QTimer(this)),
      m_sampleProvider(sampleProvider ? std::move(sampleProvider) : createPlatformResourceSampleProvider()),
      m_callbackState(std::make_shared<CallbackState>()),
      m_sampleLane(std::make_shared<SampleLane>())
{
    m_physicalMemoryBytes = installedPhysicalMemoryBytes();
    m_callbackState->owner = this;
    m_sampleLane->provider = m_sampleProvider;
    m_sampleLane->callbackState = m_callbackState;
    const auto lane = m_sampleLane;
    // Detach worker at creation, never in destructor (avoids Windows shutdown race);
    // worker owns the lane so destruction never blocks on an in-flight sample.
    std::thread([lane]() {
        while (true) {
            std::unique_lock<std::mutex> lock(lane->mutex);
            lane->changed.wait(lock, [lane]() {
                return lane->stop || lane->hasRequest;
            });
            if (lane->stop) {
                lane->hasRequest = false;
                break;
            }
            auto provider = lane->provider;
            auto callbackState = lane->callbackState;
            auto targets = std::move(lane->targets);
            auto previousSessions = std::move(lane->previousSessions);
            const qint64 elapsedMs = lane->elapsedMs;
            const bool gpuSamplingEnabled = lane->gpuSamplingEnabled;
            lane->hasRequest = false;
            lock.unlock();

            ResourceSampleProvider::Result sampled;
            try {
                provider->setGpuSamplingEnabled(gpuSamplingEnabled);
                sampled = provider->sample(targets, previousSessions, elapsedMs);
            } catch (...) {
                sampled.gpuCounterStatus = ResourceSampleProvider::GpuCounterStatus::ProviderFailed;
            }
            const auto result = std::make_shared<
                const ResourceSampleProvider::Result>(std::move(sampled));
            std::atomic_store_explicit(
                &callbackState->completed, result, std::memory_order_release);
            {
                std::lock_guard<std::mutex> ownerLock(callbackState->ownerMutex);
                if (ResourceMonitor *monitor = callbackState->owner) {
                    QMetaObject::invokeMethod(monitor, &ResourceMonitor::handleSampleCompletion, Qt::QueuedConnection);
                }
            }
        }
        lane->provider.reset();
    }).detach();
    m_timer->setTimerType(Qt::CoarseTimer);
    connect(m_timer, &QTimer::timeout, this, &ResourceMonitor::refresh);
    m_elapsed.start();
    applyEffectiveInterval();
}

ResourceMonitor::~ResourceMonitor() {
    m_timer->stop();
    if (m_callbackState) {
        std::lock_guard<std::mutex> lock(m_callbackState->ownerMutex);
        m_callbackState->owner = nullptr;
    }
    if (!m_sampleLane) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_sampleLane->mutex);
        m_sampleLane->stop = true;
    }
    m_sampleLane->changed.notify_one();
    m_sampleLane.reset();
}

double ResourceMonitor::cpuPercent() const { return m_cpuPercent; }
double ResourceMonitor::gpuPercent() const { return m_gpuPercent; }

int ResourceMonitor::effectiveIntervalMs() const
{
    return m_intervalSeconds * kMillisecondsPerSecond * (m_idle ? kIdleIntervalMultiplier : 1);
}

QSet<QString> ResourceMonitor::consumedSessionIds() const
{
    QSet<QString> ids;
    if (m_visibleConsumers.isEmpty()) {
        return ids;
    }
    ids.reserve(m_visibleConsumers.size());
    for (const VisibleConsumer &consumer : m_visibleConsumers) {
        if (consumer.sessionId.isEmpty()) {
            return {};
        }
        ids.insert(consumer.sessionId);
    }
    return ids;
}

void ResourceMonitor::applyEffectiveInterval()
{
    m_timer->setInterval(effectiveIntervalMs());
    if (m_active && !m_paused) {
        m_timer->start();
    } else {
        m_timer->stop();
    }
}

void ResourceMonitor::setIntervalSeconds(int seconds)
{
    seconds = qBound(kMinIntervalSeconds, seconds, kMaxIntervalSeconds);
    if (m_intervalSeconds == seconds) {
        return;
    }
    m_intervalSeconds = seconds;
    applyEffectiveInterval();
}

void ResourceMonitor::setActive(bool active)
{
    if (m_active == active) {
        return;
    }
    m_active = active;
    if (!m_active || m_paused) {
        m_timer->stop();
        m_pendingRefresh = false;
        return;
    }
    requestRefresh();
    applyEffectiveInterval();
}

void ResourceMonitor::setPaused(bool paused)
{
    if (m_paused == paused) {
        return;
    }
    m_paused = paused;
    if (m_paused) {
        m_timer->stop();
        m_pendingRefresh = false;
    } else if (m_active) {
        requestRefresh();
        applyEffectiveInterval();
    }
    emit pausedChanged();
}

void ResourceMonitor::setGpuSamplingEnabled(bool enabled)
{
    if (m_gpuSamplingEnabled == enabled) {
        return;
    }
    m_gpuSamplingEnabled = enabled;
    if (!m_gpuSamplingEnabled) {
        m_gpuPercent = 0;
        m_gpuCounterStatus = ResourceSampleProvider::GpuCounterStatus::NotInitialized;
        for (auto &entry : m_sessionSamples) {
            entry.gpuPercent = 0;
        }
    }
    if (m_active && !m_paused) {
        requestRefresh();
    }
}

void ResourceMonitor::setConsumerVisible(QObject *consumer, bool visible, const QString &sessionId)
{
    if (!consumer) {
        return;
    }
    const auto sessionNeedsRefresh = [this](const QString &id) {
        if (id.isEmpty()) {
            return true;
        }
        const auto found = m_sessionSamples.constFind(id);
        if (found == m_sessionSamples.constEnd() || !found->valid || found->sampledAtMs <= 0) {
            return true;
        }
        return ResourceSampleProvider::monotonicNowMs() - found->sampledAtMs >= effectiveIntervalMs();
    };
    bool needsRefresh = false;
    if (visible) {
        auto it = m_visibleConsumers.find(consumer);
        if (it == m_visibleConsumers.end()) {
            VisibleConsumer entry;
            entry.sessionId = sessionId;
            entry.destroyed = connect(consumer, &QObject::destroyed, this, [this](QObject *gone) {
                m_visibleConsumers.remove(gone);
                setActive(!m_visibleConsumers.isEmpty());
            });
            m_visibleConsumers.insert(consumer, std::move(entry));
            needsRefresh = sessionNeedsRefresh(sessionId);
        } else if (it->sessionId != sessionId) {
            it->sessionId = sessionId;
            needsRefresh = sessionNeedsRefresh(sessionId);
        }
    } else {
        const auto it = m_visibleConsumers.find(consumer);
        if (it != m_visibleConsumers.end()) {
            disconnect(it->destroyed);
            m_visibleConsumers.erase(it);
        }
    }
    const bool wasActive = m_active;
    setActive(!m_visibleConsumers.isEmpty());
    if (wasActive && m_active && !m_paused && needsRefresh) {
        requestRefresh();
    }
}

void ResourceMonitor::setIdle(bool idle)
{
    if (m_idle == idle) {
        return;
    }
    m_idle = idle;
    emit idleChanged();
    if (!m_idle && m_active && !m_paused) {
        requestRefresh();
    }
    applyEffectiveInterval();
}

QVariantMap ResourceMonitor::sessionMetrics(const QString &sessionId) const {
    QVariantMap metrics;
    const auto found = m_sessionSamples.constFind(sessionId);
    if (found == m_sessionSamples.constEnd()) {
        return metrics;
    }
    const ResourceSampleProvider::SessionSample &sample = *found;
    metrics.insert(QStringLiteral("cpuPercent"), sample.valid ? sample.cpuPercent : 0.0);
    metrics.insert(QStringLiteral("privateBytes"), sample.valid ? sample.privateBytes : qint64(0));
    metrics.insert(QStringLiteral("workingSetBytes"), sample.valid ? sample.workingSetBytes : qint64(0));
    metrics.insert(QStringLiteral("gpuPercent"), sample.valid ? sample.gpuPercent : 0.0);
    metrics.insert(QStringLiteral("memoryBytes"),
                   sample.valid ? sample.workingSetBytes : qint64(0));
    return metrics;
}

void ResourceMonitor::requestRefresh()
{
    if (m_paused) {
        return;
    }
    if (m_samplingInProgress) {
        m_pendingRefresh = true;
        return;
    }
    refresh();
}

void ResourceMonitor::refresh()
{
    if (m_paused || m_samplingInProgress || !m_targetSource || !m_sampleProvider) {
        return;
    }
    const qint64 elapsedMs = m_elapsed.restart();
    m_samplingInProgress = true;
    const QSet<QString> filter = consumedSessionIds();
    QVector<ResourceSampleProvider::SessionTarget> targets = m_targetSource();
    QSet<QString> liveIds;
    liveIds.reserve(targets.size());
    for (const ResourceSampleProvider::SessionTarget &target : std::as_const(targets)) {
        liveIds.insert(target.id);
    }
    m_liveSessionIds = std::move(liveIds);
    if (!filter.isEmpty()) {
        targets.erase(std::remove_if(targets.begin(), targets.end(),
                                     [&filter](const ResourceSampleProvider::SessionTarget &target) {
                                         return !filter.contains(target.id);
                                     }),
                      targets.end());
    }
    const auto previousSamples = m_sessionSamples;
    const bool gpuSamplingEnabled = m_gpuSamplingEnabled;
    {
        std::lock_guard<std::mutex> lock(m_sampleLane->mutex);
        if (m_sampleLane->stop) {
            m_samplingInProgress = false;
            return;
        }
        m_sampleLane->targets = std::move(targets);
        m_sampleLane->previousSessions = previousSamples;
        m_sampleLane->elapsedMs = elapsedMs;
        m_sampleLane->gpuSamplingEnabled = gpuSamplingEnabled;
        m_sampleLane->hasRequest = true;
    }
    m_sampleLane->changed.notify_one();
}

void ResourceMonitor::handleSampleCompletion()
{
    const auto result = std::atomic_exchange_explicit(
        &m_callbackState->completed,
        std::shared_ptr<const ResourceSampleProvider::Result>{},
        std::memory_order_acq_rel);
    if (!result) {
        return;
    }
    applySample(*result);
}

void ResourceMonitor::applySample(const ResourceSampleProvider::Result &sample)
{
    const qint64 nowMs = ResourceSampleProvider::monotonicNowMs();
    for (auto it = m_sessionSamples.begin(); it != m_sessionSamples.end();) {
        if (!m_liveSessionIds.contains(it.key())) {
            it = m_sessionSamples.erase(it);
        } else {
            if (!m_gpuSamplingEnabled) {
                it->gpuPercent = 0;
            }
            ++it;
        }
    }
    for (auto it = sample.sessions.cbegin(); it != sample.sessions.cend(); ++it) {
        if (!m_liveSessionIds.contains(it.key())) {
            continue;
        }
        ResourceSampleProvider::SessionSample entry = it.value();
        if (!m_gpuSamplingEnabled) {
            entry.gpuPercent = 0;
        }
        if (entry.valid && entry.sampledAtMs == 0) {
            entry.sampledAtMs = nowMs;
        }
        m_sessionSamples.insert(it.key(), std::move(entry));
    }
    m_cpuPercent = sample.cpuPercent;
    if (m_gpuSamplingEnabled) {
        m_gpuCounterStatus = sample.gpuCounterStatus;
        m_gpuPercent = sample.gpuPercent;
    } else {
        m_gpuCounterStatus = sample.gpuCounterStatus == ResourceSampleProvider::GpuCounterStatus::ProviderFailed
            ? ResourceSampleProvider::GpuCounterStatus::ProviderFailed
            : ResourceSampleProvider::GpuCounterStatus::NotInitialized;
        m_gpuPercent = 0;
    }
    m_samplingInProgress = false;
    emit metricsChanged();
    if (m_pendingRefresh) {
        m_pendingRefresh = false;
        if (m_active && !m_paused) {
            refresh();
        }
    }
}
