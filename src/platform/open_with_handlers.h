#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace span::platform {

struct OpenWithHandler {
    QString name;
    QString executable;
};

// Blocking (initializes COM on Windows); call off the GUI thread.
QList<OpenWithHandler> recommendedOpenWithHandlers(const QStringList &extensions, const QString &excludeExecutable);

QString fileExplorerExecutable();

bool openFolderWith(const QString &executable, const QString &folder, QString *error);

} // namespace span::platform
