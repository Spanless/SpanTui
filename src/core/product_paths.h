#pragma once

#include <QDir>
#include <QString>

namespace span::core {

class ProductPaths final {
public:
    ProductPaths() = delete;

    static QString portableMarkerName() { return QStringLiteral("portable.txt"); }
    static QString portableDataDirName() { return QStringLiteral("data"); }

    static QString resolveRoot(const QString &overridePath, const QString &applicationDir, const QString &dataParent);

    static QString moveLegacyDefaultRoot();
    static QString moveLegacyRoot(const QString &legacyRoot, const QString &root);

    static void setRootOverride(const QString &path);
    static QString rootOverride();

    static void installApplicationSettings();

    static QString root();
    static bool isPortable();

    static QString databasePath()
    {
        return QDir(root()).filePath(QStringLiteral("span_tui.db"));
    }

    static QString settingsPath()
    {
        return QDir(root()).filePath(QStringLiteral("settings.ini"));
    }

    static QString launchLogPath()
    {
        return QDir(root()).filePath(QStringLiteral("last-launch.log"));
    }

    static QString credentialKeyPath() { return QDir(root()).filePath(QStringLiteral("credential.key")); }

    static QString crashLogDirectory() { return root(); }
    static QString logDirectory()
    {
        return QDir(root()).filePath(QStringLiteral("logs"));
    }
    static QString cacheDirectory()
    {
        return QDir(root()).filePath(QStringLiteral("cache"));
    }
    static QString pipelineCachePath();
    static QString isolatedRunsDirectory()
    {
        return QDir(root()).filePath(QStringLiteral("isolated"));
    }
    static QString hangDiagnosticDirectory();
    static QString graphicsStartMarkerPath();
};

}
