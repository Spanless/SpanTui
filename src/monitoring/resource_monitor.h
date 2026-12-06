#pragma once

#include <QObject>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QSet>
#include <QVariantMap>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class QTimer;

class ResourceSampleProvider {
public:
    enum class GpuCounterStatus : int {
        NotInitialized = 0,
        Ready = 1,
        QueryFailed = 2,
        ProviderFailed = 3,
        Unavailable = 4,
    };

    struct SessionSample {
        QHash<quint32, qint64> lastCpuByPid;
        double cpuPercent = 0;
        double gpuPercent = 0;
        qint64 privateBytes = 0;
        qint64 workingSetBytes = 0;
        qint64 sampledAtMs = 0;
        bool valid = false;
    };

    struct SessionTarget {
        QString id;
        quint32 rootPid = 0;
        QList<quint32> jobPids;
        bool running = false;
    };

    struct Result {
        QHash<QString, SessionSample> sessions;
        double cpuPercent = 0;
        double gpuPercent = 0;
        GpuCounterStatus gpuCounterStatus = GpuCounterStatus::NotInitialized;
    };

    virtual ~ResourceSampleProvider() = default;
    static qint64 monotonicNowMs();
    virtual void setGpuSamplingEnabled(bool enabled) { Q_UNUSED(enabled); }
    virtual Result sample(
        const QVector<SessionTarget> &targets,
        const QHash<QString, SessionSample> &previousSessions,
        qint64 elapsedMs) = 0;
};

class ResourceMonitor final : public QObject {
    Q_OBJECT
    Q_PROPERTY(double cpuPercent READ cpuPercent NOTIFY metricsChanged FINAL)
    Q_PROPERTY(double gpuPercent READ gpuPercent NOTIFY metricsChanged FINAL)
    Q_PROPERTY(bool idle READ idle NOTIFY idleChanged FINAL)
    Q_PROPERTY(qint64 physicalMemoryBytes READ physicalMemoryBytes CONSTANT FINAL)

public:
    using SessionTargetSource = std::function<QVector<ResourceSampleProvider::SessionTarget>()>;

    explicit ResourceMonitor(SessionTargetSource targetSource, QObject *parent = nullptr,
                             std::shared_ptr<ResourceSampleProvider> sampleProvider = {});
    ~ResourceMonitor() override;

    double cpuPercent() const;
    double gpuPercent() const;
    bool idle() const { return m_idle; }
    bool active() const { return m_active && !m_paused; }
    bool paused() const { return m_paused; }
    bool gpuSamplingEnabled() const { return m_gpuSamplingEnabled; }
    QSet<QString> consumedSessionIds() const;
    int effectiveIntervalMs() const;
    bool samplingInProgress() const { return m_samplingInProgress; }
    int gpuCounterStatus() const { return static_cast<int>(m_gpuCounterStatus); }

    void setIntervalSeconds(int seconds);
    void setIdle(bool idle);
    void setActive(bool active);
    void setPaused(bool paused);
    void setGpuSamplingEnabled(bool enabled);
    Q_INVOKABLE void setConsumerVisible(QObject *consumer, bool visible, const QString &sessionId = {});
    Q_INVOKABLE QVariantMap sessionMetrics(const QString &sessionId) const;
    qint64 physicalMemoryBytes() const { return m_physicalMemoryBytes; }

signals:
    void metricsChanged();
    void idleChanged();
    void pausedChanged();

private:
    struct VisibleConsumer {
        QMetaObject::Connection destroyed;
        QString sessionId;
    };

    void requestRefresh();
    void refresh();
    void applyEffectiveInterval();
    void handleSampleCompletion();
    void applySample(const ResourceSampleProvider::Result &sample);
    struct CallbackState;
    struct SampleLane;
    SessionTargetSource m_targetSource;
    QTimer *m_timer = nullptr;
    QElapsedTimer m_elapsed;
    double m_cpuPercent = 0;
    double m_gpuPercent = 0;
    int m_intervalSeconds = 2;
    bool m_idle = false;
    bool m_active = false;
    bool m_paused = false;
    bool m_gpuSamplingEnabled = false;
    bool m_pendingRefresh = false;
    QHash<QObject *, VisibleConsumer> m_visibleConsumers;
    ResourceSampleProvider::GpuCounterStatus m_gpuCounterStatus =
        ResourceSampleProvider::GpuCounterStatus::NotInitialized;
    QHash<QString, ResourceSampleProvider::SessionSample> m_sessionSamples;
    QSet<QString> m_liveSessionIds;
    qint64 m_physicalMemoryBytes = 0;
    bool m_samplingInProgress = false;
    std::shared_ptr<ResourceSampleProvider> m_sampleProvider;
    std::shared_ptr<CallbackState> m_callbackState;
    std::shared_ptr<SampleLane> m_sampleLane;
};
