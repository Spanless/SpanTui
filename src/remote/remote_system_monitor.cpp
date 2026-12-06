#include "remote/remote_system_monitor.h"

#include "remote/remote_shell_channel.h"

#include <QList>

#include <algorithm>

namespace span::remote {
namespace {

constexpr int kDefaultIntervalMs = 3000;
constexpr int kIdleIntervalMultiplier = 5;
constexpr int kDiskSampleEveryTicks = 10;

bool countedInterface(const QByteArray &name)
{
    static const QList<QByteArray> skipped{"lo", "veth", "docker", "br-", "virbr"};
    return std::none_of(skipped.cbegin(), skipped.cend(), [&name](const QByteArray &prefix) {
        return prefix == "lo" ? name == prefix : name.startsWith(prefix);
    });
}

qint64 kibibytes(const QByteArray &field)
{
    bool ok = false;
    const qint64 value = field.toLongLong(&ok);
    return ok && value >= 0 ? value * 1024 : -1;
}

} // namespace

QString remoteSystemSampleScript(bool includeDisk)
{
    QString script =
        QStringLiteral("[ -r /proc/stat ] || exit 3\n"
                       "l=; IFS= read -r l < /proc/stat || [ -n \"$l\" ] && printf '%s\\n' \"$l\"\n"
                       "if [ -r /proc/meminfo ]; then\n"
                       "  while IFS= read -r l || [ -n \"$l\" ]; do\n"
                       "    case \"$l\" in\n"
                       "      MemTotal:*|MemFree:*|MemAvailable:*|Buffers:*|Cached:*) printf '%s\\n' \"$l\" ;;\n"
                       "    esac\n"
                       "  done < /proc/meminfo\n"
                       "fi\n"
                       "if [ -r /proc/net/dev ]; then\n"
                       "  { IFS= read -r _; IFS= read -r _;\n"
                       "    while IFS= read -r l || [ -n \"$l\" ]; do printf 'net %s\\n' \"$l\"; done;\n"
                       "  } < /proc/net/dev\n"
                       "fi\n"
                       "if [ -r /proc/loadavg ]; then\n"
                       "  l=; IFS= read -r l < /proc/loadavg || [ -n \"$l\" ] && printf 'load %s\\n' \"$l\"\n"
                       "fi\n");
    if (includeDisk) {
        script += QStringLiteral("d=$(df -Pk / 2>/dev/null)\n"
                                 "if [ -n \"$d\" ]; then\n"
                                 "  nl='\n'\n"
                                 "  l=${d##*\"$nl\"}\n"
                                 "  printf 'df %s\\n' \"$l\"\n"
                                 "fi\n");
    }
    script += QStringLiteral("true");
    return script;
}

std::optional<RemoteSystemSample> parseRemoteSystemSample(const QByteArray &payload)
{
    RemoteSystemSample sample;
    bool cpuSeen = false;
    QHash<QByteArray, qint64> memory;
    qint64 rx = 0;
    qint64 tx = 0;
    bool networkSeen = false;
    for (const QByteArray &rawLine : payload.split('\n')) {
        const QByteArray line = rawLine.simplified();
        const QList<QByteArray> fields = line.split(' ');
        const QByteArray &tag = fields.first();
        if (tag == "cpu" && fields.size() >= 5) {
            // Guest time is already included in user.
            quint64 total = 0;
            for (qsizetype i = 1; i < std::min<qsizetype>(fields.size(), 9); ++i) {
                total += fields.at(i).toULongLong();
            }
            sample.cpuTotal = total;
            sample.cpuIdle = fields.at(4).toULongLong() + (fields.size() > 5 ? fields.at(5).toULongLong() : 0);
            cpuSeen = true;
        } else if (fields.size() >= 2
                   && (tag == "MemTotal:" || tag == "MemFree:" || tag == "MemAvailable:" || tag == "Buffers:"
                       || tag == "Cached:")) {
            memory.insert(tag.chopped(1), kibibytes(fields.at(1)));
        } else if (tag == "net") {
            const QByteArray rest = line.mid(4);
            const qsizetype colon = rest.indexOf(':');
            if (colon <= 0) continue;
            const QByteArray name = rest.left(colon).trimmed();
            const QList<QByteArray> counters = rest.mid(colon + 1).simplified().split(' ');
            if (counters.size() < 9 || !countedInterface(name)) continue;
            rx += counters.at(0).toLongLong();
            tx += counters.at(8).toLongLong();
            networkSeen = true;
        } else if (tag == "df" && fields.size() >= 7) {
            // Read df columns from the end because filesystem names may contain spaces.
            const qsizetype n = fields.size();
            sample.diskTotalBytes = kibibytes(fields.at(n - 5));
            sample.diskUsedBytes = kibibytes(fields.at(n - 4));
        } else if (tag == "load" && fields.size() >= 4) {
            sample.loadAverage = QString::fromLatin1(fields.mid(1, 3).join(' '));
        }
    }
    if (!cpuSeen) return std::nullopt;
    sample.memoryTotalBytes = memory.value("MemTotal", -1);
    if (memory.contains("MemAvailable")) {
        sample.memoryAvailableBytes = memory.value("MemAvailable");
    } else if (memory.value("MemFree", -1) >= 0) {
        sample.memoryAvailableBytes = memory.value("MemFree") + std::max<qint64>(0, memory.value("Buffers"))
            + std::max<qint64>(0, memory.value("Cached"));
    }
    if (networkSeen) {
        sample.rxBytes = rx;
        sample.txBytes = tx;
    }
    return sample;
}

RemoteSystemMonitor::RemoteSystemMonitor(RemoteShellChannel *channel, QObject *parent)
    : QObject(parent),
      m_channel(channel),
      m_baseIntervalMs(kDefaultIntervalMs)
{
    m_timer.setTimerType(Qt::CoarseTimer);
    m_timer.setInterval(effectiveIntervalMs());
    connect(&m_timer, &QTimer::timeout, this, &RemoteSystemMonitor::poll);
    if (channel) {
        connect(channel, &RemoteShellChannel::replied, this, &RemoteSystemMonitor::handleReply);
        connect(channel, &RemoteShellChannel::requestFailed, this,
                [this](quint64 id, const QString &) { handleFailure(id); });
        connect(channel, &RemoteShellChannel::stateChanged, this, &RemoteSystemMonitor::handleChannelState);
    }
}

RemoteSystemMonitor::~RemoteSystemMonitor() = default;

qint64 RemoteSystemMonitor::memoryUsedBytes() const
{
    if (m_current.memoryTotalBytes < 0 || m_current.memoryAvailableBytes < 0) return -1;
    return std::max<qint64>(0, m_current.memoryTotalBytes - m_current.memoryAvailableBytes);
}

int RemoteSystemMonitor::effectiveIntervalMs() const
{
    return m_baseIntervalMs * (m_idle ? kIdleIntervalMultiplier : 1);
}

bool RemoteSystemMonitor::shouldBeActive() const
{
    return !m_visibleConsumers.isEmpty() && !m_paused;
}

void RemoteSystemMonitor::applyEffectiveInterval()
{
    m_timer.setInterval(effectiveIntervalMs());
}

void RemoteSystemMonitor::setInterval(int milliseconds)
{
    const int clamped = std::max(1, milliseconds);
    if (m_baseIntervalMs == clamped) {
        return;
    }
    m_baseIntervalMs = clamped;
    applyEffectiveInterval();
}

void RemoteSystemMonitor::setIdle(bool idle)
{
    if (m_idle == idle) {
        return;
    }
    m_idle = idle;
    applyEffectiveInterval();
    if (!m_idle && m_timer.isActive()) {
        poll();
    }
}

void RemoteSystemMonitor::setPaused(bool paused)
{
    if (m_paused == paused) {
        return;
    }
    m_paused = paused;
    setActive(shouldBeActive());
}

void RemoteSystemMonitor::setConsumerVisible(QObject *consumer, bool visible)
{
    if (!consumer) {
        return;
    }
    if (visible && !m_visibleConsumers.contains(consumer)) {
        m_visibleConsumers.insert(consumer, connect(consumer, &QObject::destroyed, this, [this](QObject *gone) {
                                      m_visibleConsumers.remove(gone);
                                      setActive(shouldBeActive());
                                  }));
    } else if (!visible) {
        disconnect(m_visibleConsumers.take(consumer));
    }
    setActive(shouldBeActive());
}

void RemoteSystemMonitor::setActive(bool active)
{
    if (active == m_timer.isActive()) {
        return;
    }
    if (!active) {
        m_timer.stop();
        m_pending = 0;
        m_pendingIncludedDisk = false;
        return;
    }
    m_previous.reset();
    m_sampleClock.invalidate();
    m_ticksUntilDiskSample = 0;
    m_timer.setInterval(effectiveIntervalMs());
    m_timer.start();
    poll();
}

void RemoteSystemMonitor::poll()
{
    // Don't poll a failed channel or it will re-trigger ssh password prompts every tick.
    if (!m_channel || m_pending != 0 || m_unsupported || m_channel->state() == RemoteShellChannel::State::Failed) {
        return;
    }
    const bool includeDisk = m_ticksUntilDiskSample <= 0;
    m_pendingIncludedDisk = includeDisk;
    m_pending = m_channel->submit(remoteSystemSampleScript(includeDisk));
}

void RemoteSystemMonitor::handleReply(quint64 id, int exitCode, const QByteArray &payload)
{
    if (id != m_pending) {
        return;
    }
    const bool includedDisk = m_pendingIncludedDisk;
    m_pending = 0;
    m_pendingIncludedDisk = false;
    const std::optional<RemoteSystemSample> sample = exitCode == 0 ? parseRemoteSystemSample(payload) : std::nullopt;
    if (!sample) {
        m_unsupported = true;
        clear();
        return;
    }
    if (includedDisk) {
        m_ticksUntilDiskSample = kDiskSampleEveryTicks - 1;
    } else if (m_ticksUntilDiskSample > 0) {
        --m_ticksUntilDiskSample;
    }
    RemoteSystemSample nextSample = *sample;
    if (!includedDisk && nextSample.diskTotalBytes < 0) {
        nextSample.diskTotalBytes = m_current.diskTotalBytes;
        nextSample.diskUsedBytes = m_current.diskUsedBytes;
    }
    const qint64 elapsedMs = m_sampleClock.isValid() ? m_sampleClock.restart() : 0;
    if (!m_sampleClock.isValid()) m_sampleClock.start();
    m_cpuPercent = 0;
    m_rxRate = 0;
    m_txRate = 0;
    if (m_previous && nextSample.cpuTotal >= m_previous->cpuTotal) {
        const quint64 total = nextSample.cpuTotal - m_previous->cpuTotal;
        const quint64 idle = std::min(total, nextSample.cpuIdle - std::min(nextSample.cpuIdle, m_previous->cpuIdle));
        m_cpuPercent = total > 0 ? 100.0 * double(total - idle) / double(total) : 0;
    }
    if (m_previous && elapsedMs > 0 && nextSample.rxBytes >= 0 && m_previous->rxBytes >= 0) {
        const double seconds = double(elapsedMs) / 1000.0;
        m_rxRate = double(std::max<qint64>(0, nextSample.rxBytes - m_previous->rxBytes)) / seconds;
        m_txRate = double(std::max<qint64>(0, nextSample.txBytes - m_previous->txBytes)) / seconds;
    }
    m_previous = nextSample;
    m_current = nextSample;
    m_available = true;
    m_networkAvailable = nextSample.rxBytes >= 0;
    emit sampleChanged();
}

void RemoteSystemMonitor::handleFailure(quint64 id)
{
    if (id != m_pending) {
        return;
    }
    m_pending = 0;
    m_pendingIncludedDisk = false;
    clear();
}

void RemoteSystemMonitor::handleChannelState()
{
    if (!m_channel) {
        return;
    }
    switch (m_channel->state()) {
    case RemoteShellChannel::State::Idle:
        m_unsupported = false;
        m_pending = 0;
        m_pendingIncludedDisk = false;
        clear();
        break;
    case RemoteShellChannel::State::Failed:
        m_pending = 0;
        m_pendingIncludedDisk = false;
        clear();
        break;
    case RemoteShellChannel::State::Connecting:
    case RemoteShellChannel::State::Ready: break;
    }
}

void RemoteSystemMonitor::clear()
{
    m_previous.reset();
    m_sampleClock.invalidate();
    m_ticksUntilDiskSample = 0;
    if (!m_available) {
        return;
    }
    m_current = {};
    m_cpuPercent = 0;
    m_rxRate = 0;
    m_txRate = 0;
    m_available = false;
    m_networkAvailable = false;
    emit sampleChanged();
}

} // namespace span::remote
