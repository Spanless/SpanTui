#include "application/launch_options.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using span::application::parseLaunchOptions;

class LaunchOptionsTest final : public QObject {
    Q_OBJECT

private slots:
    void parsesProjectAndTerminalModes();
    void rejectsAmbiguousOrInvalidPaths();
    void rejectsUnknownPublicOptions();
    void parsesDataDirectory();
};

void LaunchOptionsTest::parsesProjectAndTerminalModes()
{
    QTemporaryDir temporary(QDir::current().absoluteFilePath(QStringLiteral("SpanTui 参数 空格-XXXXXX")));
    QVERIFY(temporary.isValid());
    const QString directory = QDir::cleanPath(temporary.path());

    const auto project = parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--project"), directory});
    QVERIFY(project.valid());
    QVERIFY(!project.terminalMode);
    QCOMPARE(project.projectPath, QDir(directory).canonicalPath());

    const auto terminal =
        parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--terminal"), QStringLiteral("--cwd"),
                            directory, QStringLiteral("--command"), QStringLiteral("printf \"hello world\"")});
    QVERIFY(terminal.valid());
    QVERIFY(terminal.terminalMode);
    QCOMPARE(terminal.terminalCwd, QDir(directory).canonicalPath());
    QCOMPARE(terminal.commandLine, QStringLiteral("printf \"hello world\""));
}

void LaunchOptionsTest::rejectsAmbiguousOrInvalidPaths()
{
    const auto relative =
        parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--project"), QStringLiteral("relative")});
    QVERIFY(!relative.valid());

    const auto missingCwd = parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--terminal")});
    QVERIFY(!missingCwd.valid());

    const auto mixed =
        parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--terminal"), QStringLiteral("--cwd"),
                            QDir::tempPath(), QStringLiteral("--project"), QDir::tempPath()});
    QVERIFY(!mixed.valid());
}

void LaunchOptionsTest::rejectsUnknownPublicOptions()
{
    const auto typo =
        parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--projcet"), QDir::tempPath()});
    QVERIFY(!typo.valid());
    QVERIFY(typo.error.contains(QStringLiteral("Unknown option")));

    const auto harness = parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--headless")});
    QVERIFY(harness.valid());
    QVERIFY(!harness.terminalMode);
}

void LaunchOptionsTest::parsesDataDirectory()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString missing = QDir(root.path()).filePath(QStringLiteral("data/../data"));
    const auto workspace = parseLaunchOptions(
        {QStringLiteral("SpanTui.exe"), QStringLiteral("--data-dir"), missing, QStringLiteral("--safe-graphics")});
    QVERIFY2(workspace.valid(), qPrintable(workspace.error));
    QCOMPARE(workspace.dataDir, QDir::cleanPath(QDir(root.path()).filePath(QStringLiteral("data"))));
    QVERIFY(workspace.safeGraphics);

    const auto terminal =
        parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--terminal"), QStringLiteral("--cwd"),
                            root.path(), QStringLiteral("--data-dir"), root.path(), QStringLiteral("--safe-graphics")});
    QVERIFY2(terminal.valid(), qPrintable(terminal.error));
    QVERIFY(terminal.terminalMode);
    QVERIFY(terminal.safeGraphics);
    QCOMPARE(terminal.dataDir, QDir::cleanPath(root.path()));

    const auto relative =
        parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--data-dir"), QStringLiteral(".dev/data")});
    QVERIFY(!relative.valid());
    QVERIFY(relative.error.contains(QStringLiteral("--data-dir")));

    QFile file(QDir(root.path()).filePath(QStringLiteral("file")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    QVERIFY(
        !parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--data-dir"), file.fileName()}).valid());
    QVERIFY(!parseLaunchOptions({QStringLiteral("SpanTui.exe"), QStringLiteral("--data-dir")}).valid());
}

namespace spantui::test {
std::unique_ptr<QObject> createLaunchOptionsTest()
{
    return std::make_unique<LaunchOptionsTest>();
}
} // namespace spantui::test

#include "launch_options_test.moc"
