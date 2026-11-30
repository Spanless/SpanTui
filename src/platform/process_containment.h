#pragma once

#include <QString>
#include <QStringList>

#include <QtGlobal>

namespace span::platform::process {

void installApplicationContainment();

bool applicationJobActive();
bool applicationJobContainsProcess(quint32 processId);

quint32 startOwnedProcess(const QString &executable, const QStringList &arguments, const QString &workingDirectory,
                          QString *errorMessage = nullptr);

// Breaks away from the Windows application job so the child outlives SpanTui.
quint32 startUnaffiliatedProcess(const QString &executable, const QStringList &arguments,
                                 const QString &workingDirectory, QString *errorMessage = nullptr);

} // namespace span::platform::process
