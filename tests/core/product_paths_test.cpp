#include "core/product_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using span::core::ProductPaths;

namespace {

QString absolute(const QString &relative)
{
    return QDir::rootPath() + relative;
}

void writeFile(const QString &path, const QByteArray &contents = "x")
{
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(contents), contents.size());
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class ProductPathsTest final : public QObject {
    Q_OBJECT

private slots:
    void cleanup();
    void defaultsToLocalAppData();
    void portableMarkerKeepsDataNextToExecutable();
    void overrideWinsOverPortable();
    void movesLegacySettingsIntoSettingsIni();
    void movesLegacyRootIntoMissingRoot();

private:
    QByteArray m_appData = qgetenv("APPDATA");
    QByteArray m_localAppData = qgetenv("LOCALAPPDATA");
};

void ProductPathsTest::cleanup()
{
    ProductPaths::setRootOverride(QString());
    qputenv("APPDATA", m_appData);
    qputenv("LOCALAPPDATA", m_localAppData);
}

void ProductPathsTest::defaultsToLocalAppData()
{
    QTemporaryDir app;
    QVERIFY(app.isValid());
    QCOMPARE(ProductPaths::resolveRoot(QString(), app.path(), QStringLiteral("C:/Users/u/AppData/Local")),
             QStringLiteral("C:/Users/u/AppData/Local/SpanTui"));
}

void ProductPathsTest::portableMarkerKeepsDataNextToExecutable()
{
    QTemporaryDir app;
    QVERIFY(app.isValid());
    writeFile(QDir(app.path()).filePath(ProductPaths::portableMarkerName()));
    QCOMPARE(ProductPaths::resolveRoot(QString(), app.path(), QStringLiteral("C:/Local")),
             QDir(app.path()).filePath(QStringLiteral("data")));
}

void ProductPathsTest::overrideWinsOverPortable()
{
    QTemporaryDir app;
    QVERIFY(app.isValid());
    writeFile(QDir(app.path()).filePath(ProductPaths::portableMarkerName()));
    QCOMPARE(ProductPaths::resolveRoot(absolute(QStringLiteral("work/repo/.dev/data/../data")), app.path(),
                                       absolute(QStringLiteral("Local"))),
             absolute(QStringLiteral("work/repo/.dev/data")));

    ProductPaths::setRootOverride(app.path());
    QCOMPARE(ProductPaths::root(), QDir::cleanPath(app.path()));
    QCOMPARE(ProductPaths::rootOverride(), app.path());
    QVERIFY(!ProductPaths::isPortable());
}

void ProductPathsTest::movesLegacySettingsIntoSettingsIni()
{
    QTemporaryDir data;
    QVERIFY(data.isValid());
    ProductPaths::setRootOverride(data.path());
    const QString legacy = QDir(data.path()).filePath(QStringLiteral("Span/SpanTui.ini"));
    writeFile(legacy, QByteArrayLiteral("[localUpdate]\nsourcePath=C:/updates\n"));

    ProductPaths::installApplicationSettings();

    QVERIFY(!QFileInfo::exists(legacy));
    QVERIFY(!QFileInfo::exists(QDir(data.path()).filePath(QStringLiteral("Span"))));
    const QSettings settings(ProductPaths::settingsPath(), QSettings::IniFormat);
    QCOMPARE(settings.value(QStringLiteral("localUpdate/sourcePath")).toString(), QStringLiteral("C:/updates"));
}

void ProductPathsTest::movesLegacyRootIntoMissingRoot()
{
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const QString legacy = QDir(profile.path()).filePath(QStringLiteral("Roaming/Span/SpanTui"));
    const QString root = QDir(profile.path()).filePath(QStringLiteral("Local/SpanTui"));
    writeFile(QDir(legacy).filePath(QStringLiteral("span_tui.db")), QByteArrayLiteral("db"));

    QCOMPARE(ProductPaths::moveLegacyRoot(legacy, root), QString());

    QCOMPARE(readFile(QDir(root).filePath(QStringLiteral("span_tui.db"))), QByteArrayLiteral("db"));
    QVERIFY(!QFileInfo::exists(legacy));
    QVERIFY(!QFileInfo::exists(QDir(profile.path()).filePath(QStringLiteral("Roaming/Span"))));

    // Existing destination root must never be overwritten by a leftover legacy folder.
    writeFile(QDir(legacy).filePath(QStringLiteral("span_tui.db")), QByteArrayLiteral("old"));
    writeFile(QDir(root).filePath(QStringLiteral("span_tui.db")), QByteArrayLiteral("new"));
    QCOMPARE(ProductPaths::moveLegacyRoot(legacy, root), QString());
    QCOMPARE(readFile(QDir(root).filePath(QStringLiteral("span_tui.db"))), QByteArrayLiteral("new"));
    QCOMPARE(readFile(QDir(legacy).filePath(QStringLiteral("span_tui.db"))), QByteArrayLiteral("old"));
}

namespace spantui::test {
std::unique_ptr<QObject> createProductPathsTest()
{
    return std::make_unique<ProductPathsTest>();
}
} // namespace spantui::test

#include "product_paths_test.moc"
