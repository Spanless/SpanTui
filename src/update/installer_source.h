#pragma once

#include <QCoreApplication>
#include <QString>
#include <QVariantMap>

class InstallerSource final {
    Q_DECLARE_TR_FUNCTIONS(InstallerSource)

public:
    enum class ImageKind { Installed, Portable, ReleaseBundle, Development };

    static ImageKind imageKind(const QString &imageDirectory);

    struct Result {
        bool available = false;
        bool failed = false;
        QString reason;
        QString installer;
        QString sha256;
        QString availableVersion;
    };

    static Result probe(const QString &folder, const QString &imageDirectory, const QString &currentVersion);

    static bool isInstallerName(const QString &fileName);
    static bool isNewer(const QString &version, const QString &builtAtUtc, const QString &currentVersion,
                        const QString &currentBuiltAtUtc);
    static QVariantMap readBuildStamp(const QString &directory);
    static QString stampFileName();
    static QString manifestFileName();
    static QString platformSlot();
};
