#pragma once

#include "monitoring/resource_monitor.h"

#include <memory>

std::shared_ptr<ResourceSampleProvider> createPlatformResourceSampleProvider();

qint64 installedPhysicalMemoryBytes();

struct OwnProcessCounters {
    qint64 privateBytes = -1;
    qint64 workingSetBytes = -1;
    int handles = -1;
    int threads = -1;
};
OwnProcessCounters ownProcessCounters();
