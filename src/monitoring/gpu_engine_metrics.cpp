#include "monitoring/gpu_engine_metrics.h"

#include <QLatin1StringView>
#include <limits>

namespace {

constexpr QLatin1StringView kPidPrefix("pid_");

} // namespace

quint32 parseGpuEnginePid(QStringView instanceName)
{
    const qsizetype at = instanceName.indexOf(kPidPrefix, 0, Qt::CaseInsensitive);
    if (at < 0) {
        return 0;
    }

    qsizetype i = at + kPidPrefix.size();
    quint64 pid = 0;
    bool any = false;
    while (i < instanceName.size()) {
        const ushort ch = instanceName.at(i).unicode();
        if (ch < '0' || ch > '9') {
            break;
        }
        any = true;
        pid = pid * 10ull + quint64(ch - '0');
        if (pid > std::numeric_limits<quint32>::max()) {
            return 0;
        }
        ++i;
    }
    return any ? quint32(pid) : 0;
}

// Peak across parallel engines (not summed) to match Task Manager.
double gpuPercentForPids(const QVector<GpuEngineReading> &readings, const QSet<quint32> &pids)
{
    if (pids.isEmpty() || readings.isEmpty()) {
        return 0;
    }

    double peak = 0;
    bool any = false;
    for (const GpuEngineReading &reading : readings) {
        if (reading.pid == 0 || !pids.contains(reading.pid)) {
            continue;
        }
        any = true;
        if (reading.utilization > peak) {
            peak = reading.utilization;
        }
    }
    if (!any) {
        return 0;
    }
    if (peak < 0) {
        return 0;
    }
    if (peak > 100) {
        return 100;
    }
    return peak;
}
