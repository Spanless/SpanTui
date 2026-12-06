#include "core/product_paths.h"
#include "update/github_release.h"
#include "update/installer_source.h"
#include "update/update_service.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <memory>

using span::core::OperationOutcome;

namespace {

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QString sha256Of(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString installerName(const QString &version)
{
    return QStringLiteral("SpanTui-%1-Setup.exe").arg(version);
}

bool writeInstalledImage(const QString &directory, const QString &version = {}, const QString &builtAtUtc = {})
{
    QJsonObject stamp;
    if (!version.isEmpty()) stamp.insert(QStringLiteral("version"), version);
    if (!builtAtUtc.isEmpty()) stamp.insert(QStringLiteral("builtAtUtc"), builtAtUtc);
    return writeFile(QDir(directory).filePath(QStringLiteral("unins000.exe")), "uninstaller")
        && writeFile(QDir(directory).filePath(QStringLiteral("spantui-build.json")), QJsonDocument(stamp).toJson());
}

OperationOutcome outcomeOf(const QSignalSpy &finished, int index = 0)
{
    return qvariant_cast<OperationOutcome>(finished.at(index).at(0));
}

QJsonObject releaseJson(const QString &tag, const QJsonArray &assets, bool prerelease = false, bool draft = false)
{
    return {{QStringLiteral("tag_name"), tag},
            {QStringLiteral("html_url"), QStringLiteral("https://github.com/Spanless/SpanTui/releases/tag/") + tag},
            {QStringLiteral("prerelease"), prerelease},
            {QStringLiteral("draft"), draft},
            {QStringLiteral("assets"), assets}};
}

QJsonObject assetJson(const QString &name, const QUrl &url, const QString &digest = {})
{
    QJsonObject asset{{QStringLiteral("name"), name}, {QStringLiteral("browser_download_url"), url.toString()}};
    if (!digest.isEmpty()) asset.insert(QStringLiteral("digest"), digest);
    return asset;
}

QString updatesDirectory()
{
    return QDir(span::core::ProductPaths::cacheDirectory()).filePath(QStringLiteral("updates"));
}

QString recordedArgumentsPath()
{
    return QDir::temp().filePath(QStringLiteral("argv.txt"));
}

QUrl writeFeed(const QTemporaryDir &dir, const QJsonObject &release)
{
    const QString path = dir.filePath(QStringLiteral("latest.json"));
    writeFile(path, QJsonDocument(release).toJson());
    return QUrl::fromLocalFile(path);
}

#ifdef Q_OS_WIN
QByteArray argvEchoChild()
{
    return readFile(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("argv_echo_child.exe")));
}

QStringList recordedArguments()
{
    const QString path = recordedArgumentsPath();
    if (!QTest::qWaitFor([&path]() { return QFileInfo::exists(path); }, 10000)) return {};
    const QStringList arguments = QString::fromUtf8(readFile(path)).split(QLatin1Char('\n'));
    QFile::remove(path);
    return arguments;
}
#endif

} // namespace

class UpdateServiceTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void rejectsUnstableOrIncompleteReleases();
    void classifiesTheRunningImage();
    void localApplyRefusesDigestMismatch();
    void remoteApplyRefusesDigestMismatch();
    void remoteApplyStartsTheDownloadedInstaller();

private:
    QTemporaryDir m_dataRoot;
    QString m_prevOrg;
    QString m_prevApp;
    QString m_prevVersion;
};

void UpdateServiceTest::initTestCase()
{
    QVERIFY(m_dataRoot.isValid());
    m_prevOrg = QCoreApplication::organizationName();
    m_prevApp = QCoreApplication::applicationName();
    m_prevVersion = QCoreApplication::applicationVersion();
    span::core::ProductPaths::setRootOverride(m_dataRoot.path());
    QCoreApplication::setOrganizationName(QStringLiteral("SpanTuiTest"));
    QCoreApplication::setApplicationName(QStringLiteral("UpdateServiceTest"));
    QCoreApplication::setApplicationVersion(QStringLiteral("1.0.0"));
}

void UpdateServiceTest::cleanupTestCase()
{
    span::core::ProductPaths::setRootOverride(QString());
    QCoreApplication::setOrganizationName(m_prevOrg);
    QCoreApplication::setApplicationName(m_prevApp);
    QCoreApplication::setApplicationVersion(m_prevVersion);
}

void UpdateServiceTest::init()
{
    QFile::remove(span::core::ProductPaths::settingsPath());
    QFile::remove(recordedArgumentsPath());
}

void UpdateServiceTest::rejectsUnstableOrIncompleteReleases()
{
    const QString digest = QString(64, QLatin1Char('A'));
    const QJsonArray validAssets{
        assetJson(QStringLiteral("SpanTui-1.2.3-portable.zip"), QUrl(QStringLiteral("https://example.com/p.zip"))),
        assetJson(QStringLiteral("SpanTui-1.2.3-Setup.exe"), QUrl(QStringLiteral("https://example.com/setup.exe")),
                  QStringLiteral("sha256:") + digest)};
    const GitHubRelease stable =
        GitHubRelease::fromJson(QJsonDocument(releaseJson(QStringLiteral("v1.2.3"), validAssets)).toJson());
    QVERIFY2(stable.ok, qPrintable(stable.error));
    QCOMPARE(stable.version, QStringLiteral("1.2.3"));
    QCOMPARE(stable.assetName, QStringLiteral("SpanTui-1.2.3-Setup.exe"));
    QCOMPARE(stable.assetSha256, digest.toLower());

    QVERIFY(GitHubRelease::isNewer(QStringLiteral("0.10.0"), QStringLiteral("0.9.0")));
    QVERIFY(!GitHubRelease::isNewer(QStringLiteral("1.0.0"), QStringLiteral("1.0.0")));
    QVERIFY(!GitHubRelease::isNewer(QStringLiteral("0.9.9"), QStringLiteral("1.0.0")));

    const QJsonArray assets{
        assetJson(QStringLiteral("SpanTui-1.2.3-Setup.exe"), QUrl(QStringLiteral("https://example.com/s.exe")))};
    const auto parse = [](const QJsonObject &object) {
        return GitHubRelease::fromJson(QJsonDocument(object).toJson());
    };
    QVERIFY(!parse(releaseJson(QStringLiteral("v1.2.3"), assets, true)).ok);
    QVERIFY(!parse(releaseJson(QStringLiteral("v1.2.3"), assets, false, true)).ok);
    QVERIFY(!parse(releaseJson(QStringLiteral("v1.3.0-beta.1"), assets)).ok);
    QVERIFY(!parse(releaseJson(QStringLiteral("v1.2.3"), {})).ok);
    QVERIFY(!GitHubRelease::fromJson("not json").ok);
    const GitHubRelease noInstaller = parse(releaseJson(
        QStringLiteral("v1.2.3"),
        {assetJson(QStringLiteral("SpanTui-1.2.3-portable.zip"), QUrl(QStringLiteral("https://example.com/p.zip")))}));
    QVERIFY(!noInstaller.ok);
    QVERIFY(!noInstaller.error.isEmpty());
}

void UpdateServiceTest::classifiesTheRunningImage()
{
    QTemporaryDir installed;
    QTemporaryDir portable;
    QTemporaryDir build;
    QTemporaryDir bundles;
    QVERIFY(installed.isValid() && portable.isValid() && build.isValid() && bundles.isValid());
    QVERIFY(writeInstalledImage(installed.path()));
    QVERIFY(writeFile(portable.filePath(QStringLiteral("portable.txt")), "portable"));
    QVERIFY(writeFile(portable.filePath(QStringLiteral("unins000.exe")), "uninstaller"));
    const QString release = bundles.filePath(QStringLiteral("SpanTui.app/Contents/MacOS"));
    const QString devBundle = bundles.filePath(QStringLiteral("dev/SpanTui-test.app/Contents/MacOS"));
    QVERIFY(writeFile(QDir(release).filePath(QStringLiteral("SpanTui")), "app"));
    QVERIFY(writeFile(QDir(devBundle).filePath(QStringLiteral("SpanTui-test")), "app"));
    QCOMPARE(InstallerSource::imageKind(installed.path()), InstallerSource::ImageKind::Installed);
    QCOMPARE(InstallerSource::imageKind(portable.path()), InstallerSource::ImageKind::Portable);
    QCOMPARE(InstallerSource::imageKind(build.path()), InstallerSource::ImageKind::Development);
    QCOMPARE(InstallerSource::imageKind(release), InstallerSource::ImageKind::ReleaseBundle);
    QCOMPARE(InstallerSource::imageKind(devBundle), InstallerSource::ImageKind::Development);

    UpdateService service;
    QSignalSpy status(&service, &UpdateService::statusChanged);
    service.setImageDirectory(build.path());
    QVERIFY(!service.canInstall());
    const QString developmentReason = service.cannotInstallReason();
    QVERIFY(!developmentReason.isEmpty());
    service.setImageDirectory(installed.path());
    QVERIFY(service.canInstall());
    QVERIFY(service.cannotInstallReason().isEmpty());
    service.setImageDirectory(portable.path());
    QVERIFY(!service.canInstall());
    QVERIFY(service.cannotInstallReason().contains(QStringLiteral("Portable")));
    service.setImageDirectory(release);
    QVERIFY(!service.canInstall());
    const QString bundleReason = service.cannotInstallReason();
    QVERIFY2(bundleReason.contains(QStringLiteral("-macos-arm64.zip")), qPrintable(bundleReason));
    QVERIFY2(bundleReason.contains(QDir::toNativeSeparators(span::core::ProductPaths::root())),
             qPrintable(bundleReason));
    QVERIFY(service.downloadPageUrl().toString().contains(QStringLiteral("/releases/")));
    service.setImageDirectory(devBundle);
    QCOMPARE(service.cannotInstallReason(), developmentReason);
    QCOMPARE(status.count(), 5);
}

void UpdateServiceTest::localApplyRefusesDigestMismatch()
{
    QTemporaryDir image;
    QTemporaryDir packages;
    QVERIFY(image.isValid() && packages.isValid());
    QVERIFY(writeInstalledImage(image.path(), QStringLiteral("1.0.0"), QStringLiteral("2026-01-01T00:00:00Z")));
    const QString version = QStringLiteral("999.0.0");
    const QString fileName = installerName(version);
    const QString slot = packages.filePath(version + QStringLiteral("/") + InstallerSource::platformSlot());
    QVERIFY(writeFile(QDir(slot).filePath(fileName), QByteArrayLiteral("local installer bytes")));
    const QJsonObject manifest{
        {QStringLiteral("version"), version},
        {QStringLiteral("builtAtUtc"), QStringLiteral("2026-01-02T00:00:00Z")},
        {QStringLiteral("artifacts"),
         QJsonArray{QJsonObject{{QStringLiteral("file"), fileName},
                                {QStringLiteral("sha256"), QString(64, QLatin1Char('0'))}}}},
    };
    QVERIFY(writeFile(QDir(slot).filePath(InstallerSource::manifestFileName()), QJsonDocument(manifest).toJson()));

    UpdateService service;
    service.setImageDirectory(image.path());
    service.setLocalSourcePath(packages.path());
    service.setLocalSourceEnabled(true);
    QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 5000);
    QVERIFY(service.updateAvailable());

    QSignalSpy finished(&service, &UpdateService::progressFinished);
    QSignalSpy failed(&service, &UpdateService::updateFailed);
    QVERIFY(service.applyAndRestart());
    QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 10000);
    QCOMPARE(failed.count(), 1);
    QCOMPARE(outcomeOf(finished), OperationOutcome::Failed);
    QVERIFY(!service.applying());
    QCOMPARE(service.applySteps().size(), 3);
    QCOMPARE(service.applyStep(), 1);
    QCOMPARE(service.applyError(), failed.at(0).at(0).toString());
    QVERIFY(!QFileInfo::exists(QDir(updatesDirectory()).filePath(fileName)));
}

void UpdateServiceTest::remoteApplyRefusesDigestMismatch()
{
    QTemporaryDir image;
    QTemporaryDir feed;
    QVERIFY(image.isValid() && feed.isValid());
    QVERIFY(writeInstalledImage(image.path()));
    const QString installer = feed.filePath(installerName(QStringLiteral("999.0.0")));
    QVERIFY(writeFile(installer, QByteArrayLiteral("not the published bytes")));
    UpdateService service;
    service.setImageDirectory(image.path());
    service.setReleaseFeedUrl(
        writeFeed(feed,
                  releaseJson(QStringLiteral("v999.0.0"),
                              {assetJson(installerName(QStringLiteral("999.0.0")), QUrl::fromLocalFile(installer),
                                         QStringLiteral("sha256:") + QString(64, QLatin1Char('0')))})));
    service.checkNow(false, false);
    QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 5000);
    QVERIFY(service.updateAvailable());

    QSignalSpy started(&service, &UpdateService::progressStarted);
    QSignalSpy finished(&service, &UpdateService::progressFinished);
    QSignalSpy failed(&service, &UpdateService::updateFailed);
    QVERIFY(service.applyAndRestart());
    QCOMPARE(started.count(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 10000);
    QCOMPARE(failed.count(), 1);
    QCOMPARE(outcomeOf(finished), OperationOutcome::Failed);
    QVERIFY(!service.applying());
    QCOMPARE(service.applySteps().size(), 3);
    QCOMPARE(service.applyStep(), 1);
    QCOMPARE(service.applyError(), failed.at(0).at(0).toString());
    QVERIFY(!QFileInfo::exists(QDir(updatesDirectory()).filePath(installerName(QStringLiteral("999.0.0")))));
    QVERIFY(service.updateAvailable());
}

void UpdateServiceTest::remoteApplyStartsTheDownloadedInstaller()
{
#ifndef Q_OS_WIN
    QSKIP("Windows Setup.exe installer launch runs on Windows only.");
#else
    QTemporaryDir image;
    QTemporaryDir feed;
    QVERIFY(image.isValid() && feed.isValid());
    QVERIFY(writeInstalledImage(image.path()));
    const QByteArray bytes = argvEchoChild();
    QVERIFY(!bytes.isEmpty());
    const QString published = feed.filePath(QStringLiteral("published.exe"));
    QVERIFY(writeFile(published, bytes));
    UpdateService service;
    service.setImageDirectory(image.path());
    service.setReleaseFeedUrl(
        writeFeed(feed,
                  releaseJson(QStringLiteral("v999.0.0"),
                              {assetJson(installerName(QStringLiteral("999.0.0")), QUrl::fromLocalFile(published),
                                         QStringLiteral("sha256:") + sha256Of(bytes))})));
    service.checkNow(false, false);
    QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 5000);
    QVERIFY(service.updateAvailable());

    QSignalSpy finished(&service, &UpdateService::progressFinished);
    QVERIFY(service.applyAndRestart());
    QCOMPARE(service.applySteps().size(), 3);
    QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty(), 10000);
    QCOMPARE(outcomeOf(finished, finished.count() - 1), OperationOutcome::Succeeded);
    QCOMPARE(service.applyStep(), 2);
    const QStringList arguments = recordedArguments();
    QVERIFY2(arguments.contains(QStringLiteral("/SILENT")), qPrintable(arguments.join(' ')));
    QCOMPARE(readFile(QDir(updatesDirectory()).filePath(installerName(QStringLiteral("999.0.0")))), bytes);
#endif
}

namespace spantui::test {
std::unique_ptr<QObject> createUpdateServiceTest()
{
    return std::make_unique<UpdateServiceTest>();
}
} // namespace spantui::test

#include "update_service_test.moc"
