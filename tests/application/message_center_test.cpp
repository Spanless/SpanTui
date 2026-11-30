#include "application/message_center.h"

#include <QCoreApplication>
#include <QEvent>
#include <QMessageLogContext>
#include <QTest>
#include <QThread>

#include <memory>
#include <stdexcept>

using span::application::MessageCenter;
using span::application::MessageKind;

namespace {

class ThrowingObject final : public QObject {
protected:
    void customEvent(QEvent *) override
    {
        throw std::runtime_error("boom from event");
    }
};

class WorkerObject final : public QObject {
    Q_OBJECT

public:
    void postFromThisThread(const QString &body)
    {
        if (auto *center = MessageCenter::instance()) center->post(MessageKind::Error, body);
    }
};

} // namespace

class MessageCenterTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void postsFromWorkerThread();
    void notifySwallowsCppExceptions();
    void logSinkForwardsEveryWarningAndCritical();
    void warningDuringInsertIsDeferredNotNested();

private:
    MessageCenter *center() const { return MessageCenter::instance(); }

    std::unique_ptr<MessageCenter> m_center;
};

void MessageCenterTest::initTestCase()
{
    m_center = std::make_unique<MessageCenter>();
}

void MessageCenterTest::cleanupTestCase()
{
    QCoreApplication::processEvents();
    m_center.reset();
}

void MessageCenterTest::init()
{
    QVERIFY(center());
    QCoreApplication::processEvents();
    center()->clear();
    center()->setInboxOpen(false);
}

void MessageCenterTest::postsFromWorkerThread()
{
    WorkerObject worker;
    QThread thread;
    worker.moveToThread(&thread);
    thread.start();
    QVERIFY(QMetaObject::invokeMethod(
        &worker, [&worker]() { worker.postFromThisThread(QStringLiteral("from worker")); },
        Qt::BlockingQueuedConnection));
    QTRY_COMPARE(center()->count(), 1);
    QCOMPARE(center()->data(center()->index(0), MessageCenter::BodyRole).toString(), QStringLiteral("from worker"));
    thread.quit();
    QVERIFY(thread.wait(2000));
}

void MessageCenterTest::notifySwallowsCppExceptions()
{
    ThrowingObject thrower;
    QEvent event(QEvent::User);
    QVERIFY(QCoreApplication::sendEvent(&thrower, &event));
    QCOMPARE(center()->count(), 1);
    QCOMPARE(center()->data(center()->index(0), MessageCenter::KindRole).toString(), QStringLiteral("error"));
    QVERIFY(center()
                ->data(center()->index(0), MessageCenter::BodyRole)
                .toString()
                .contains(QStringLiteral("boom from event")));
}

void MessageCenterTest::logSinkForwardsEveryWarningAndCritical()
{
    const QMessageLogContext qmlContext(__FILE__, __LINE__, Q_FUNC_INFO, "qt.qml.binding");
    center()->postFromLog(QtWarningMsg, qmlContext,
                          QStringLiteral("qrc:/x.qml:1: Unable to assign [undefined] to double"));
    QCOMPARE(center()->count(), 0);
    QTRY_COMPARE(center()->count(), 1);

    const QMessageLogContext appContext(__FILE__, __LINE__, Q_FUNC_INFO, "default");
    center()->postFromLog(QtWarningMsg, appContext, QStringLiteral("Application error: already posted"));
    QTRY_COMPARE(center()->count(), 2);

    const QMessageLogContext fontContext(__FILE__, __LINE__, Q_FUNC_INFO, "qt.text.font.db");
    center()->postFromLog(QtWarningMsg, fontContext, QStringLiteral("OpenType support missing"));
    QTRY_COMPARE(center()->count(), 3);

    center()->postFromLog(QtCriticalMsg, appContext, QStringLiteral("persistence failed"));
    QTRY_COMPARE(center()->count(), 4);
    QCOMPARE(center()->data(center()->index(0), MessageCenter::KindRole).toString(), QStringLiteral("error"));
    QCOMPARE(center()->unreadErrorCount(), 1);
}

void MessageCenterTest::warningDuringInsertIsDeferredNotNested()
{
    center()->attachToQtLogging();
    int inserts = 0;
    const auto connection =
        connect(center(), &QAbstractItemModel::rowsInserted, this, [&](const QModelIndex &, int first, int last) {
            ++inserts;
            QCOMPARE(first, 0);
            QCOMPARE(last, 0);
            QCOMPARE(center()->rowCount(), inserts);
        });
    connect(
        center(), &QAbstractItemModel::rowsInserted, this, []() { qWarning("warning raised by a model consumer"); },
        Qt::SingleShotConnection);

    center()->post(MessageKind::Error, QStringLiteral("first"));
    QCOMPARE(center()->count(), 1);
    QCOMPARE(inserts, 1);
    QTRY_COMPARE(center()->count(), 2);
    QCOMPARE(inserts, 2);
    QCOMPARE(center()->data(center()->index(0), MessageCenter::BodyRole).toString(),
             QStringLiteral("warning raised by a model consumer"));
    disconnect(connection);
}

namespace spantui::test {
std::unique_ptr<QObject> createMessageCenterTest()
{
    return std::make_unique<MessageCenterTest>();
}
} // namespace spantui::test

#include "message_center_test.moc"
