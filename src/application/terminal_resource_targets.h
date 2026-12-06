#pragma once

#include "monitoring/resource_monitor.h"

#include <QSet>
#include <QString>

namespace span::terminal {
class TerminalManager;
}

QVector<ResourceSampleProvider::SessionTarget> terminalResourceTargets(const span::terminal::TerminalManager &terminals,
                                                                       const QSet<QString> &sessionIds = {});
