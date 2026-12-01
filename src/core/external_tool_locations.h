#pragma once

#include "core/external_tools.h"

#include <QString>
#include <QStringList>

namespace span::core {

QString executableFileName(const QString &baseName);

QStringList persistedSearchPath();

QStringList knownToolDirectories(ExternalTool tool);

}
