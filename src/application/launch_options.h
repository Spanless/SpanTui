#pragma once

#include <QString>
#include <QStringList>

namespace span::application {

struct LaunchOptions {
    bool terminalMode = false;
    bool safeGraphics = false;
    QString projectPath;
    QString dataDir;
    QString terminalCwd;
    QString commandLine;
    QString error;

    bool valid() const { return error.isEmpty(); }
};

LaunchOptions parseLaunchOptions(const QStringList &arguments);

}
