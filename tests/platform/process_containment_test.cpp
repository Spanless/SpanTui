#include "platform/process_containment.h"
#include "platform/script_launch.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>

namespace {

DWORD parentProcessId(DWORD processId)
{
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return 0;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD parent = 0;
    for (BOOL found = Process32FirstW(snapshot, &entry); found; found = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == processId) {
            parent = entry.th32ParentProcessID;
            break;
        }
    }
    CloseHandle(snapshot);
    return parent;
}

void terminatePid(quint32 processId)
{
    if (processId == 0) {
        return;
    }
    const HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(processId));
    if (!process) {
        return;
    }
    TerminateProcess(process, 1);
    CloseHandle(process);
}

} // namespace

class ProcessContainmentTest final : public QObject {
    Q_OBJECT

private slots:
    void applicationJobContainsCurrentProcessAfterInstall();
    void unaffiliatedChildBreaksAwayFromApplicationJob();
    void argumentsReachTheChildUnchanged();
    void scriptCommandLineNeutralizesPowerShellQuotes();
};

void ProcessContainmentTest::applicationJobContainsCurrentProcessAfterInstall()
{
    span::platform::process::installApplicationContainment();
    if (!span::platform::process::applicationJobActive())
        QSKIP("Host already placed this process in a job that rejects nesting.");

    const QString cmd = QStandardPaths::findExecutable(QStringLiteral("cmd.exe"));
    QVERIFY(!cmd.isEmpty());
    QString error;
    const quint32 pid = span::platform::process::startOwnedProcess(
        cmd,
        {QStringLiteral("/d"), QStringLiteral("/c"), QStringLiteral("ping"),
         QStringLiteral("-n"), QStringLiteral("6"), QStringLiteral("127.0.0.1")},
        QString(),
        &error);
    QVERIFY2(pid != 0, qPrintable(error));
    QCOMPARE(parentProcessId(DWORD(pid)), GetCurrentProcessId());
    QVERIFY2(span::platform::process::applicationJobContainsProcess(pid),
             "Owned child must belong to the application job.");
    terminatePid(pid);
}

void ProcessContainmentTest::unaffiliatedChildBreaksAwayFromApplicationJob()
{
    span::platform::process::installApplicationContainment();
    if (!span::platform::process::applicationJobActive())
        QSKIP("Host already placed this process in a job that rejects nesting.");

    const QString cmd = QStandardPaths::findExecutable(QStringLiteral("cmd.exe"));
    QVERIFY(!cmd.isEmpty());
    QString error;
    const quint32 pid = span::platform::process::startUnaffiliatedProcess(
        cmd,
        {QStringLiteral("/d"), QStringLiteral("/c"), QStringLiteral("ping"),
         QStringLiteral("-n"), QStringLiteral("6"), QStringLiteral("127.0.0.1")},
        QString(),
        &error);
    QVERIFY2(pid != 0, qPrintable(error));
    QCOMPARE(parentProcessId(DWORD(pid)), GetCurrentProcessId());
    QVERIFY2(!span::platform::process::applicationJobContainsProcess(pid),
             "Unaffiliated child must leave the application job.");
    terminatePid(pid);
}

void ProcessContainmentTest::argumentsReachTheChildUnchanged()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString child = dir.filePath(QStringLiteral("with space/argv_echo_child.exe"));
    QVERIFY(QDir().mkpath(QFileInfo(child).absolutePath()));
    QVERIFY(QFile::copy(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("argv_echo_child.exe")),
                        child));
    const QStringList arguments{
        QStringLiteral("plain"),         QStringLiteral("two words"),
        QStringLiteral("quote\"inside"), QStringLiteral("dir with space\\"),
        QStringLiteral("back\\slash"),   QString(),
        QStringLiteral("tab\there"),     QStringLiteral("测试 路径"),
    };

    QString error;
    const quint32 pid = span::platform::process::startOwnedProcess(child, arguments, dir.path(), &error);
    QVERIFY2(pid != 0, qPrintable(error));
    const QString recorded = dir.filePath(QStringLiteral("argv.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(recorded), 10000);
    QFile file(recorded);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(file.readAll()).split(QLatin1Char('\n')), arguments);
}

void ProcessContainmentTest::scriptCommandLineNeutralizesPowerShellQuotes()
{
    const QString asciiQuoted = span::platform::scriptCommandLine(QStringLiteral("C:\\proj\\test's.ps1"));
    QVERIFY(asciiQuoted.contains(QStringLiteral("& 'C:\\proj\\test''s.ps1'")));

    const QString injected = QStringLiteral("C:\\proj\\evil\u2019; calc; \u2018\u201a\u201b.ps1");
    const QString safe = span::platform::scriptCommandLine(injected);
    const QString expected =
        QStringLiteral("& 'C:\\proj\\evil\u2019\u2019; calc; \u2018\u2018\u201a\u201a\u201b\u201b.ps1'");
    QVERIFY2(safe.contains(expected), qPrintable(safe));

    QCOMPARE(span::platform::scriptCommandLine(QStringLiteral("C:\\proj\\bad\"quote.ps1")), QString());
    QCOMPARE(span::platform::scriptCommandLine(QStringLiteral("C:\\proj\\bad\u201cquote.ps1")), QString());
    QCOMPARE(span::platform::scriptCommandLine(QStringLiteral("C:\\proj\\bad\u201dquote.ps1")), QString());
    QCOMPARE(span::platform::scriptCommandLine(QStringLiteral("C:\\proj\\bad\u201equote.ps1")), QString());
    QCOMPARE(span::platform::scriptCommandLine(QStringLiteral("C:\\proj\\bad\nline.ps1")), QString());
    QCOMPARE(span::platform::scriptCommandLine(QStringLiteral("C:\\proj\\bad\rline.ps1")), QString());
    QCOMPARE(span::platform::scriptCommandLine(QStringLiteral("C:\\proj\\notes.txt")), QString());
}

QTEST_GUILESS_MAIN(ProcessContainmentTest)

#include "process_containment_test.moc"
