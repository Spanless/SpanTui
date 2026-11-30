#pragma once

#include <QSet>
#include <QStringView>
#include <QVector>

struct GpuEngineReading {
    quint32 pid = 0;
    double utilization = 0;
};

quint32 parseGpuEnginePid(QStringView instanceName);

double gpuPercentForPids(const QVector<GpuEngineReading> &readings, const QSet<quint32> &pids);
