#include "sccache_launcher_core.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

using spantui::sccache_launcher::BaseDirEntry;
using spantui::sccache_launcher::BaseDirKind;
using spantui::sccache_launcher::deduceOriginFromDepfile;
using spantui::sccache_launcher::parseBaseDirsFile;
using spantui::sccache_launcher::quoteWindowsArg;
using spantui::sccache_launcher::rewriteDepfileContent;

namespace {

void writeTextFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(bytes), bytes.size());
}

QByteArray readTextFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString launcherExecutablePath()
{
    const QString baseName =
#ifdef Q_OS_WIN
        QStringLiteral("spantui_sccache_launcher.exe");
#else
        QStringLiteral("spantui_sccache_launcher");
#endif
    return QDir(QCoreApplication::applicationDirPath()).filePath(baseName);
}

int runLauncherWithDummyChild(const QString &sourceDir, const QString &binaryDir, const QString &basedirsFile,
                              const QString &depFile, const QString &inputFile, int childExitCode)
{
    QStringList args;
    args << QStringLiteral("--source-dir=") + sourceDir << QStringLiteral("--binary-dir=") + binaryDir
         << QStringLiteral("--basedirs-file=") + basedirsFile << QStringLiteral("--");

#ifdef Q_OS_WIN
    args << QStringLiteral("cmd.exe") << QStringLiteral("/c")
         << (childExitCode == 0 ? QStringLiteral("rem") : QStringLiteral("exit /b %1 & rem").arg(childExitCode));
#else
    args << QStringLiteral("/bin/sh") << QStringLiteral("-c") << QStringLiteral("exit %1").arg(childExitCode)
         << QStringLiteral("_");
#endif

    args << QStringLiteral("-MF") << depFile << QStringLiteral("-c") << inputFile;

    QProcess process;
    process.start(launcherExecutablePath(), args);
    if (!process.waitForFinished(10000)) {
        return -1;
    }
    return process.exitCode();
}

} // namespace

class SccacheLauncherTest final : public QObject {
    Q_OBJECT

private slots:
    void parsesBaseDirsFileAndDeduplicates();
    void rewritesForeignPathsWithoutTouchingSiblingPrefixes();
    void prefersLongestNestedBuildPrefixOverSourceRoot();
    void handlesWindowsMixedSlashesCaseInsensitivityAndSpaces();
    void collapsesRelativeParentSegmentsFromQtMocDepfiles();
    void deducesDeletedWorktreeOriginFromInputFile();
    void returnsFalseWhenDepfileAlreadyMatchesCheckout();
    void quotesWindowsCommandLineArguments();
    void launcherExecutableRewritesDepfileAndPropagatesExitCode();
};

void SccacheLauncherTest::parsesBaseDirsFileAndDeduplicates()
{
    const std::vector<BaseDirEntry> entries = parseBaseDirsFile("# comment line\n"
                                                                "S /repo/SpanTui/\n"
                                                                "B /cache/main/\r\n"
                                                                "S /repo/SpanTui\n"
                                                                "X /ignored/path\n"
                                                                "B C:\\build\\main\\\n");

    QCOMPARE(entries.size(), std::size_t{3});
    QCOMPARE(entries[0].kind, BaseDirKind::Source);
    QCOMPARE(QString::fromStdString(entries[0].path), QStringLiteral("/repo/SpanTui"));
    QCOMPARE(entries[1].kind, BaseDirKind::Binary);
    QCOMPARE(QString::fromStdString(entries[1].path), QStringLiteral("/cache/main"));
    QCOMPARE(entries[2].kind, BaseDirKind::Binary);
    QCOMPARE(QString::fromStdString(entries[2].path), QStringLiteral("C:/build/main"));
}

void SccacheLauncherTest::rewritesForeignPathsWithoutTouchingSiblingPrefixes()
{
    const std::vector<BaseDirEntry> entries = {
        {BaseDirKind::Source, "/repo/SpanTui"},
        {BaseDirKind::Binary, "/cache/main"},
    };
    const std::string dep = "src/core/foo.cpp.o: \\\n"
                            "  /repo/SpanTui/src/core/foo.cpp \\\n"
                            "  /repo/SpanTui/src/core/foo.h \\\n"
                            "  /repo/SpanTui.worktrees/wt-1/src/core/local.h \\\n"
                            "  /cache/main/src/core/SpanCore_autogen/include/foo.moc \\\n"
                            "  /opt/homebrew/include/qt/QtCore/qstring.h\n";

    std::string rewritten;
    const bool changed =
        rewriteDepfileContent(dep, "/repo/SpanTui.worktrees/wt-1", "/cache/wt-1",
                              "/repo/SpanTui.worktrees/wt-1/src/core/foo.cpp", entries, false, &rewritten);
    QVERIFY(changed);
    const std::string expected = "src/core/foo.cpp.o: \\\n"
                                 "  /repo/SpanTui.worktrees/wt-1/src/core/foo.cpp \\\n"
                                 "  /repo/SpanTui.worktrees/wt-1/src/core/foo.h \\\n"
                                 "  /repo/SpanTui.worktrees/wt-1/src/core/local.h \\\n"
                                 "  /cache/wt-1/src/core/SpanCore_autogen/include/foo.moc \\\n"
                                 "  /opt/homebrew/include/qt/QtCore/qstring.h\n";
    QCOMPARE(QString::fromStdString(rewritten), QString::fromStdString(expected));
}

void SccacheLauncherTest::prefersLongestNestedBuildPrefixOverSourceRoot()
{
    const std::vector<BaseDirEntry> entries = {
        {BaseDirKind::Source, "/repo/SpanTui"},
        {BaseDirKind::Binary, "/repo/SpanTui/target/build"},
        {BaseDirKind::Binary, "/repo/SpanTui/target/build/release"},
    };
    const std::string dep = "app.o: /repo/SpanTui/src/main.cpp "
                            "/repo/SpanTui/target/build/release/gen.h "
                            "/repo/SpanTui/target/build/other.h\n";

    std::string rewritten;
    const bool changed = rewriteDepfileContent(dep, "/repo/wt-a", "/cache/wt-a/release", "/repo/wt-a/src/main.cpp",
                                               entries, false, &rewritten);
    QVERIFY(changed);
    const std::string expected = "app.o: /repo/wt-a/src/main.cpp "
                                 "/cache/wt-a/release/gen.h "
                                 "/cache/wt-a/release/other.h\n";
    QCOMPARE(QString::fromStdString(rewritten), QString::fromStdString(expected));
}

void SccacheLauncherTest::handlesWindowsMixedSlashesCaseInsensitivityAndSpaces()
{
    const std::vector<BaseDirEntry> entries = {
        {BaseDirKind::Source, "C:/My Projects/SpanTui"},
        {BaseDirKind::Binary, "D:/Cache Dir/main"},
    };
    const std::string dep = "foo.obj: c:\\My\\ Projects\\SpanTui\\src\\foo.cpp "
                            "C:/my\\ projects/spantui/src/foo.h "
                            "d:/cache\\ dir/main/autogen/mocs.cpp\n";

    std::string rewritten;
    const bool changed = rewriteDepfileContent(dep, "C:/Work Space/wt-1", "D:/Build Out/wt-1",
                                               "C:/Work Space/wt-1/src/foo.cpp", entries, true, &rewritten);
    QVERIFY(changed);
    const std::string expected = "foo.obj: C:/Work\\ Space/wt-1/src/foo.cpp "
                                 "C:/Work\\ Space/wt-1/src/foo.h "
                                 "D:/Build\\ Out/wt-1/autogen/mocs.cpp\n";
    QCOMPARE(QString::fromStdString(rewritten), QString::fromStdString(expected));
}

void SccacheLauncherTest::collapsesRelativeParentSegmentsFromQtMocDepfiles()
{
    const std::vector<BaseDirEntry> entries = {
        {BaseDirKind::Source, "/Users/dev/project/span/SpanTui"},
        {BaseDirKind::Binary, "/Users/dev/cache/workspaces/span-tui/qt/main"},
    };
    const std::string dep =
        "src/platform/CMakeFiles/SpanPlatform.dir/SpanPlatform_autogen/mocs_compilation.cpp.o: \\\n"
        "  /Users/dev/cache/workspaces/span-tui/qt/main/src/platform/SpanPlatform_autogen/mocs_compilation.cpp \\\n"
        "  /Users/dev/cache/workspaces/span-tui/qt/main/src/platform/SpanPlatform_autogen/2XSJLH2FHN/"
        "../../../../../../../../../project/span/SpanTui/src/platform/diagnostics/graphics_startup.h\n";

    std::string rewritten;
    const bool changed = rewriteDepfileContent(
        dep, "/Users/dev/project/span/SpanTui.worktrees/wt-1", "/Users/dev/cache/workspaces/span-tui/qt/wt-1",
        "/Users/dev/cache/workspaces/span-tui/qt/wt-1/src/platform/SpanPlatform_autogen/mocs_compilation.cpp", entries,
        false, &rewritten);
    QVERIFY(changed);
    const std::string expected =
        "src/platform/CMakeFiles/SpanPlatform.dir/SpanPlatform_autogen/mocs_compilation.cpp.o: \\\n"
        "  /Users/dev/cache/workspaces/span-tui/qt/wt-1/src/platform/SpanPlatform_autogen/mocs_compilation.cpp \\\n"
        "  /Users/dev/project/span/SpanTui.worktrees/wt-1/src/platform/diagnostics/graphics_startup.h\n";
    QCOMPARE(QString::fromStdString(rewritten), QString::fromStdString(expected));
}

void SccacheLauncherTest::deducesDeletedWorktreeOriginFromInputFile()
{
    const std::string dep = "src/core/foo.cpp.o: \\\n"
                            "  /ephemeral/deleted-wt/src/core/foo.cpp \\\n"
                            "  /ephemeral/deleted-wt/src/core/foo.h\n";

    const std::optional<BaseDirEntry> deduced = deduceOriginFromDepfile(dep, "/repo/wt-current/src/core/foo.cpp",
                                                                        "/repo/wt-current", "/cache/wt-current", false);
    QVERIFY(deduced.has_value());
    QCOMPARE(deduced->kind, BaseDirKind::Source);
    QCOMPARE(QString::fromStdString(deduced->path), QStringLiteral("/ephemeral/deleted-wt"));

    std::string rewritten;
    const bool changed = rewriteDepfileContent(dep, "/repo/wt-current", "/cache/wt-current",
                                               "/repo/wt-current/src/core/foo.cpp", {}, false, &rewritten);
    QVERIFY(changed);
    const std::string expected = "src/core/foo.cpp.o: \\\n"
                                 "  /repo/wt-current/src/core/foo.cpp \\\n"
                                 "  /repo/wt-current/src/core/foo.h\n";
    QCOMPARE(QString::fromStdString(rewritten), QString::fromStdString(expected));
}

void SccacheLauncherTest::returnsFalseWhenDepfileAlreadyMatchesCheckout()
{
    const std::vector<BaseDirEntry> entries = {
        {BaseDirKind::Source, "/repo/SpanTui"},
        {BaseDirKind::Source, "/repo/wt-1"},
    };
    const std::string dep = "foo.o: /repo/wt-1/src/a.cpp /repo/wt-1/src/a.h\n";

    std::string rewritten;
    QVERIFY(
        !rewriteDepfileContent(dep, "/repo/wt-1", "/cache/wt-1", "/repo/wt-1/src/a.cpp", entries, false, &rewritten));
}

void SccacheLauncherTest::quotesWindowsCommandLineArguments()
{
    QCOMPARE(QString::fromStdWString(quoteWindowsArg(L"")), QStringLiteral("\"\""));
    QCOMPARE(QString::fromStdWString(quoteWindowsArg(L"C:\\tools\\sccache.exe")),
             QStringLiteral("C:\\tools\\sccache.exe"));
    QCOMPARE(QString::fromStdWString(quoteWindowsArg(L"-DSPANTUI_VERSION=\"0.1.1\"")),
             QStringLiteral("\"-DSPANTUI_VERSION=\\\"0.1.1\\\"\""));
    QCOMPARE(QString::fromStdWString(quoteWindowsArg(L"C:\\Program Files\\My Dir\\")),
             QStringLiteral("\"C:\\Program Files\\My Dir\\\\\""));
}

void SccacheLauncherTest::launcherExecutableRewritesDepfileAndPropagatesExitCode()
{
    QVERIFY2(QFile::exists(launcherExecutablePath()), qPrintable(launcherExecutablePath()));

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString basedirsFile = tempDir.filePath(QStringLiteral("spantui-basedirs.txt"));
    writeTextFile(basedirsFile, "S /origin/main\nB /origin/build\n");

    const QString depFile = tempDir.filePath(QStringLiteral("sample.cpp.o.d"));
    const QByteArray rawDep =
        "sample.cpp.o: /origin/main/src/sample.cpp /origin/main/src/sample.h /origin/build/gen.h\n";
    writeTextFile(depFile, rawDep);

    // Non-zero child exit propagates immediately and leaves depfile untouched.
    const int failRc =
        runLauncherWithDummyChild(QStringLiteral("/current/wt"), QStringLiteral("/current/build"), basedirsFile,
                                  depFile, QStringLiteral("/current/wt/src/sample.cpp"), 7);
    QCOMPARE(failRc, 7);
    QCOMPARE(readTextFile(depFile), rawDep);

    // Zero child exit rewrites all foreign prefixes to the current checkout.
    const int okRc = runLauncherWithDummyChild(QStringLiteral("/current/wt"), QStringLiteral("/current/build"),
                                               basedirsFile, depFile, QStringLiteral("/current/wt/src/sample.cpp"), 0);
    QCOMPARE(okRc, 0);
    QCOMPARE(readTextFile(depFile),
             QByteArray("sample.cpp.o: /current/wt/src/sample.cpp /current/wt/src/sample.h /current/build/gen.h\n"));
}

QTEST_GUILESS_MAIN(SccacheLauncherTest)
#include "sccache_launcher_test.moc"
