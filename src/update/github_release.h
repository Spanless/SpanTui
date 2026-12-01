#pragma once

#include <QByteArray>
#include <QCoreApplication>
#include <QString>
#include <QUrl>

class GitHubRelease final {
    Q_DECLARE_TR_FUNCTIONS(GitHubRelease)

public:
    static QString repository();
    static QUrl latestReleaseUrl();

    static GitHubRelease fromJson(const QByteArray &json);
    static bool isNewer(const QString &version, const QString &than);

    bool ok = false;
    QString error;
    QString tag;
    QString version;
    QString pageUrl;
    QString assetName;
    QUrl assetUrl;
    QString assetSha256;
};
