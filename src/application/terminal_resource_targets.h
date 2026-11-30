#pragma once

#include "monitoring/resource_monitor.h"

namespace span::terminal {
class TerminalManager;
}

QVector<ResourceSampleProvider::SessionTarget>
terminalResourceTargets(const span::terminal::TerminalManager &terminals);
