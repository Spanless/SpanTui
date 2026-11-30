#include "remote/remote_transfer_queue.h"
#include "remote/ssh_command.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace span::remote;

class SshCommandTest final : public QObject {
    Q_OBJECT

private slots:
    void rejectsOptionLikeAndMalformedValues_data();
    void rejectsOptionLikeAndMalformedValues();
    void terminalArgumentsEndOptionsBeforeHost();
    void shellArgumentsRunPosixShellWithoutTty();
    void sftpKeepsAskpassUsableInBatchMode();
    void windowsCommandLineQuotesLikeMsvc();
    void posixSplitCommandLineRoundTrips_data();
    void posixSplitCommandLineRoundTrips();
    void shellQuoteSurvivesSingleQuotes();
};

void SshCommandTest::rejectsOptionLikeAndMalformedValues_data()
{
    QTest::addColumn<QString>("host");
    QTest::addColumn<int>("port");
    QTest::addColumn<QString>("user");
    QTest::addColumn<int>("expected");

    QTest::newRow("empty host") << QString() << 22 << QString() << int(EndpointError::Host);
    QTest::newRow("option host") << QStringLiteral("-oProxyCommand=calc") << 22 << QString()
                                 << int(EndpointError::Host);
    QTest::newRow("space in host") << QStringLiteral("a b") << 22 << QString()
                                   << int(EndpointError::Host);
    QTest::newRow("percent in host") << QStringLiteral("h%n") << 22 << QString()
                                     << int(EndpointError::Host);
    QTest::newRow("port zero") << QStringLiteral("h") << 0 << QString() << int(EndpointError::Port);
    QTest::newRow("port too large") << QStringLiteral("h") << 65536 << QString()
                                    << int(EndpointError::Port);
    QTest::newRow("option user") << QStringLiteral("h") << 22 << QStringLiteral("-oX=y")
                                 << int(EndpointError::User);
    QTest::newRow("quote in user") << QStringLiteral("h") << 22 << QStringLiteral("a\"b")
                                   << int(EndpointError::User);
}

void SshCommandTest::rejectsOptionLikeAndMalformedValues()
{
    QFETCH(QString, host);
    QFETCH(int, port);
    QFETCH(QString, user);
    QFETCH(int, expected);
    QCOMPARE(int(checkEndpoint({host, port, user, QString()})), expected);
}

void SshCommandTest::terminalArgumentsEndOptionsBeforeHost()
{
    const QStringList arguments = sshTerminalArguments(
        {QStringLiteral("example.com"), 2222, QStringLiteral("alice"), QString()});
    QVERIFY(!arguments.contains(QStringLiteral("-T")));
    QVERIFY(!arguments.contains(QStringLiteral("-i")));
    const qsizetype separator = arguments.indexOf(QStringLiteral("--"));
    QVERIFY(separator > 0);
    QCOMPARE(arguments.mid(separator), (QStringList{QStringLiteral("--"), QStringLiteral("example.com")}));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("-p")) + 1), QStringLiteral("2222"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("-l")) + 1), QStringLiteral("alice"));
}

void SshCommandTest::shellArgumentsRunPosixShellWithoutTty()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString key = dir.filePath(QStringLiteral("id_ed25519"));
    QFile file(key);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    const QStringList arguments = sshShellArguments({QStringLiteral("h"), 22, QString(), key});
    QCOMPARE(arguments.constFirst(), QStringLiteral("-T"));
    QCOMPARE(arguments.constLast(), QStringLiteral("exec /bin/sh"));
    QCOMPARE(arguments.at(arguments.size() - 2), QStringLiteral("h"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("-i")) + 1), QDir::toNativeSeparators(key));
    QVERIFY(arguments.contains(QStringLiteral("IdentitiesOnly=yes")));
    QVERIFY(!arguments.contains(QStringLiteral("-l")));
}

void SshCommandTest::sftpKeepsAskpassUsableInBatchMode()
{
    const QStringList arguments = sftpBatchArguments(
        {QStringLiteral("h"), 2200, QStringLiteral("bob"), QString()});
    const qsizetype batchMode = arguments.indexOf(QStringLiteral("BatchMode=no"));
    const qsizetype batch = arguments.indexOf(QStringLiteral("-b"));
    QVERIFY(batchMode > 0);
    QVERIFY(batch > batchMode);
    QCOMPARE(arguments.at(batch + 1), QStringLiteral("-"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("-P")) + 1), QStringLiteral("2200"));
    QVERIFY(arguments.contains(QStringLiteral("User=bob")));
    QCOMPARE(arguments.mid(arguments.size() - 2), (QStringList{QStringLiteral("--"), QStringLiteral("h")}));
}

void SshCommandTest::windowsCommandLineQuotesLikeMsvc()
{
    QCOMPARE(windowsCommandLine(QStringLiteral("C:\\Windows\\ssh.exe"),
                                {QStringLiteral("-p"), QStringLiteral("22")}),
             QStringLiteral("C:\\Windows\\ssh.exe -p 22"));
    QCOMPARE(windowsCommandLine(QStringLiteral("C:\\Program Files\\ssh.exe"),
                                {QStringLiteral("a b"), QString()}),
             QStringLiteral("\"C:\\Program Files\\ssh.exe\" \"a b\" \"\""));
    QCOMPARE(windowsCommandLine(QStringLiteral("x"), {QStringLiteral("a\\\"b"), QStringLiteral("c d\\")}),
             QStringLiteral("x \"a\\\\\\\"b\" \"c d\\\\\""));
}

void SshCommandTest::posixSplitCommandLineRoundTrips_data()
{
    QTest::addColumn<QString>("program");
    QTest::addColumn<QStringList>("arguments");

    QTest::newRow("plain") << QStringLiteral("/usr/bin/ssh")
                           << QStringList{QStringLiteral("-p"), QStringLiteral("22"), QStringLiteral("--"),
                                          QStringLiteral("host")};
    QTest::newRow("spaces-and-tabs") << QStringLiteral("/Users/me/My Tools/ssh")
                                     << QStringList{QStringLiteral("-i"),
                                                    QStringLiteral("/Users/me/key dir/id\ted25519"),
                                                    QStringLiteral("hello world")};
    QTest::newRow("embedded-and-edge-quotes")
        << QStringLiteral("ssh")
        << QStringList{QStringLiteral("a\"b"), QStringLiteral("\"lead"), QStringLiteral("trail\""),
                       QStringLiteral("\"\""), QStringLiteral("\" \""),  QStringLiteral("\"")};
    QTest::newRow("backslashes-and-single-quotes")
        << QStringLiteral("/opt/bin/ssh")
        << QStringList{QStringLiteral("a\\\"b"), QStringLiteral("c d\\"), QStringLiteral("it's"),
                       QStringLiteral("'single'"), QStringLiteral("path\\\\dir\\")};
}

void SshCommandTest::posixSplitCommandLineRoundTrips()
{
    QFETCH(QString, program);
    QFETCH(QStringList, arguments);
    const QString commandLine = posixSplitCommandLine(program, arguments);
    QStringList expected{program};
    expected += arguments;
    QCOMPARE(QProcess::splitCommand(commandLine), expected);
}

void SshCommandTest::shellQuoteSurvivesSingleQuotes()
{
    QCOMPARE(shellQuote(QStringLiteral("/srv/a b")), QStringLiteral("'/srv/a b'"));
    QCOMPARE(shellQuote(QStringLiteral("it's")), QStringLiteral("'it'\\''s'"));
    QCOMPARE(shellQuote(QStringLiteral("$(rm -rf /)")), QStringLiteral("'$(rm -rf /)'"));

    const QByteArray upload =
        RemoteTransferQueue::batchScript(RemoteTransferQueue::Direction::Upload,
                                         {QDir::toNativeSeparators(QStringLiteral("C:/data/a*.txt")),
                                          QDir::toNativeSeparators(QStringLiteral("C:/data/dir"))},
                                         QStringLiteral("/srv/in box"));
    QCOMPARE(upload, QByteArray("put -r \"C:/data/a*.txt\" \"/srv/in box\"\n"
                                "put -r \"C:/data/dir\" \"/srv/in box\"\n"));
}

std::unique_ptr<QObject> createSshCommandTest()
{
    return std::make_unique<SshCommandTest>();
}

#include "ssh_command_test.moc"
