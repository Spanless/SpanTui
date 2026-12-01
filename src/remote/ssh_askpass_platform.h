#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

// Helper runs before QCoreApplication exists; keep Qt-app-free.
namespace span::remote::askpass_platform {

quint32 parentProcessId();

bool processParent(quint32 processId, quint32 *parent, QString *executableName);

QString promptArgument(int argc, char **argv);

bool exchange(const QString &endpoint, const QByteArray &request, QByteArray *reply);

bool writeStandardOutput(const QByteArray &bytes);

QString terminalProcessCommandLine(const QString &program, const QStringList &arguments);

} // namespace span::remote::askpass_platform
