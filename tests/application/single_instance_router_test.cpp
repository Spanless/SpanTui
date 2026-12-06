#include "application/single_instance_router.h"
#include "platform/instance_lock.h"
#include "platform/local_endpoint.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QtTest>

#include <memory>

using span::application::SingleInstanceRouter;
using span::platform::localEndpointAddress;

namespace {

QString uniqueEndpoint()
{
    return QStringLiteral("SpanTui-router-test-%1").arg(QUuid::createUuid().toString(QUuid::Id128).left(16));
}

void swallowPendingConnections(QLocalServer *server)
{
    while (QLocalSocket *socket = server->nextPendingConnection()) {
        QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket]() { Q_UNUSED(socket->readAll()); });
    }
}

QByteArray exchange(const QString &endpoint, const QByteArray &request)
{
    QLocalSocket client;
    client.connectToServer(localEndpointAddress(endpoint));
    if (!client.waitForConnected(2000) || client.write(request) != request.size()) return {};
    QByteArray response;
    return QTest::qWaitFor([&]() { return (response += client.readAll()).contains('\n'); }, 3000) ? response
                                                                                                  : QByteArray();
}

int runClient(const QString &endpoint, const QString &projectPath, QString *stderrText = nullptr)
{
    QProcess secondary;
    QSignalSpy finished(&secondary, qOverload<int, QProcess::ExitStatus>(&QProcess::finished));
    secondary.start(QCoreApplication::applicationFilePath(),
                    {QStringLiteral("--single-instance-client"), endpoint, projectPath});
    if (!secondary.waitForStarted(5000)) {
        if (stderrText) *stderrText = secondary.errorString();
        return -1;
    }
    if (!finished.wait(8000)) {
        if (stderrText) *stderrText = secondary.errorString();
        secondary.kill();
        secondary.waitForFinished(1000);
        return -1;
    }
    if (stderrText) *stderrText = QString::fromLocal8Bit(secondary.readAllStandardError());
    return secondary.exitStatus() == QProcess::NormalExit ? secondary.exitCode() : -1;
}

} // namespace

class SingleInstanceRouterTest final : public QObject {
    Q_OBJECT

private slots:
    void coldPrimaryStillAcceptsForward();
    void rejectsMissingDirectoryWithoutBecomingPrimary();
    void failsWhenPrimaryNeverAcknowledges();
    void retriedRequestActivatesOnce();
    void destructionDoesNotWaitForAcceptThread();
    void primaryHandoffKeepsReplacementEndpointAliveAndAbortsPendingClient();
};

void SingleInstanceRouterTest::coldPrimaryStillAcceptsForward()
{
    QTemporaryDir project;
    QVERIFY(project.isValid());
    const QString endpoint = uniqueEndpoint();

    SingleInstanceRouter primary(nullptr, endpoint);
    QString error;
    QCOMPARE(primary.startOrForward(QString(), &error), SingleInstanceRouter::StartResult::Primary);
    QSignalSpy activation(&primary, &SingleInstanceRouter::activationRequested);

    QProcess secondary;
    secondary.start(QCoreApplication::applicationFilePath(),
                    {QStringLiteral("--single-instance-client"), endpoint, project.path()});
    QVERIFY2(secondary.waitForStarted(5000), qPrintable(secondary.errorString()));
    QVERIFY2(secondary.waitForFinished(5000), qPrintable(secondary.errorString()));
    QCOMPARE(secondary.exitStatus(), QProcess::NormalExit);
    QVERIFY2(secondary.exitCode() == 0, secondary.readAllStandardError().constData());

    QTRY_COMPARE_WITH_TIMEOUT(activation.count(), 1, 5000);
    QCOMPARE(activation.takeFirst().at(0).toString(), QDir(project.path()).canonicalPath());
}

void SingleInstanceRouterTest::rejectsMissingDirectoryWithoutBecomingPrimary()
{
    const QString endpoint = uniqueEndpoint();
    SingleInstanceRouter primary(nullptr, endpoint);
    QString error;
    QCOMPARE(primary.startOrForward(QString(), &error), SingleInstanceRouter::StartResult::Primary);
    QSignalSpy activation(&primary, &SingleInstanceRouter::activationRequested);

    const QString missing = QDir::temp().filePath(
        QStringLiteral("span-tui-missing-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    QVERIFY(!QFileInfo::exists(missing));

    QString stderrText;
    int exitCode = runClient(endpoint, missing, &stderrText);
    QVERIFY2(exitCode == 2, qPrintable(QStringLiteral("exit %1: %2").arg(exitCode).arg(stderrText)));
    QCOMPARE(activation.count(), 0);

    exitCode = runClient(endpoint, QString(), &stderrText);
    QVERIFY2(exitCode == 0, qPrintable(QStringLiteral("exit %1: %2").arg(exitCode).arg(stderrText)));
    QTRY_COMPARE_WITH_TIMEOUT(activation.count(), 1, 5000);
    QCOMPARE(activation.takeFirst().at(0).toString(), QString());
}

void SingleInstanceRouterTest::failsWhenPrimaryNeverAcknowledges()
{
    const QString endpoint = uniqueEndpoint();
    span::platform::InstanceLock primaryLock;
    QVERIFY(primaryLock.tryAcquire(endpoint));
    QThread serverThread;
    auto *silent = new QLocalServer;
    silent->setSocketOptions(QLocalServer::UserAccessOption);
    silent->moveToThread(&serverThread);
    QObject::connect(&serverThread, &QThread::started, silent,
                     [silent, endpoint]() { silent->listen(localEndpointAddress(endpoint)); });
    QObject::connect(silent, &QLocalServer::newConnection, silent, [silent]() { swallowPendingConnections(silent); });
    serverThread.start();
    QTRY_VERIFY_WITH_TIMEOUT(silent->isListening(), 2000);

    SingleInstanceRouter secondary(nullptr, endpoint);
    QString error;
    QCOMPARE(secondary.startOrForward(QString(), &error), SingleInstanceRouter::StartResult::Failed);
    QVERIFY2(error.contains(QStringLiteral("acknowledge")), qPrintable(error));

    QMetaObject::invokeMethod(
        silent,
        [silent]() {
            silent->close();
            QLocalServer::removeServer(silent->serverName());
            silent->deleteLater();
        },
        Qt::BlockingQueuedConnection);
    serverThread.quit();
    QVERIFY(serverThread.wait(3000));
}

void SingleInstanceRouterTest::retriedRequestActivatesOnce()
{
    QTemporaryDir project;
    QVERIFY(project.isValid());
    const QString endpoint = uniqueEndpoint();
    SingleInstanceRouter primary(nullptr, endpoint);
    QString error;
    QCOMPARE(primary.startOrForward(QString(), &error), SingleInstanceRouter::StartResult::Primary);
    QSignalSpy activation(&primary, &SingleInstanceRouter::activationRequested);

    const QByteArray request =
        QStringLiteral(R"({"version":1,"projectPath":"%1","requestId":"retry-1"})")
            .arg(QDir::fromNativeSeparators(project.path()))
            .toUtf8()
        + '\n';
    const QByteArray first = exchange(endpoint, request);
    QVERIFY2(first.contains(R"("accepted":true)"), first.constData());
    const QByteArray retried = exchange(endpoint, request);
    QVERIFY2(retried.contains(R"("accepted":true)"), retried.constData());
    QTRY_COMPARE_WITH_TIMEOUT(activation.count(), 1, 3000);
    QTest::qWait(100);
    QCOMPARE(activation.count(), 1);
}

void SingleInstanceRouterTest::destructionDoesNotWaitForAcceptThread()
{
    auto *router = new SingleInstanceRouter(nullptr, uniqueEndpoint());
    QString error;
    QCOMPARE(router->startOrForward(QString(), &error), SingleInstanceRouter::StartResult::Primary);
    QElapsedTimer destruction;
    destruction.start();
    delete router;
    QVERIFY2(destruction.elapsed() < 100, "SingleInstanceRouter destruction waited for accept thread");
}

void SingleInstanceRouterTest::primaryHandoffKeepsReplacementEndpointAliveAndAbortsPendingClient()
{
    const QString endpoint = uniqueEndpoint();
    auto primary1 = std::make_unique<SingleInstanceRouter>(nullptr, endpoint);
    QString error;
    QCOMPARE(primary1->startOrForward(QString(), &error), SingleInstanceRouter::StartResult::Primary);

    QLocalSocket pendingClient;
    pendingClient.connectToServer(localEndpointAddress(endpoint));
    QVERIFY(pendingClient.waitForConnected(2000));
    const QByteArray partial(R"({"version":1,"projectPath":""})");
    QCOMPARE(pendingClient.write(partial), partial.size());
    pendingClient.flush();

    QElapsedTimer teardown;
    teardown.start();
    primary1.reset();
    QVERIFY2(teardown.elapsed() < 100, "SingleInstanceRouter teardown with open client waited too long");
    QVERIFY(QTest::qWaitFor([&]() { return pendingClient.state() == QLocalSocket::UnconnectedState; }, 2000));
    QVERIFY(!pendingClient.readAll().contains("accepted"));

    SingleInstanceRouter primary2(nullptr, endpoint);
    QCOMPARE(primary2.startOrForward(QString(), &error), SingleInstanceRouter::StartResult::Primary);
    QSignalSpy activation(&primary2, &SingleInstanceRouter::activationRequested);

    const QByteArray request(R"({"version":1,"projectPath":"","requestId":"handoff-1"})"
                             "\n");
    const QByteArray response = exchange(endpoint, request);
    QVERIFY2(response.contains(R"("accepted":true)"), response.constData());
    QTRY_COMPARE_WITH_TIMEOUT(activation.count(), 1, 3000);
}

namespace spantui::test {
std::unique_ptr<QObject> createSingleInstanceRouterTest()
{
    return std::make_unique<SingleInstanceRouterTest>();
}
} // namespace spantui::test

#include "single_instance_router_test.moc"
