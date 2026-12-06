#pragma once

#include <QString>
#include <QStringList>

namespace span::core {

enum class ExternalTool {
    Git,
    Ssh,
    Sftp,
    Tailscale,
};

QString toolId(ExternalTool tool);

// GUI thread only.
QString toolExecutable(ExternalTool tool);
bool toolExecutablePublished(ExternalTool tool);
void setToolExecutable(ExternalTool tool, const QString &path);

QString defaultToolExecutable(ExternalTool tool);

QStringList executableSearchPath();
void invalidateExecutableSearchPathCache();

QString findExecutableIn(const QString &fileName, const QStringList &directories);

}
