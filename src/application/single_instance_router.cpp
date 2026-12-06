#include "application/single_instance_router.h"

#include "core/product_identity.h"
#include "core/product_paths.h"
#include "platform/instance_lock.h"
#include "platform/local_endpoint.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMetaObject>
#include <QPointer>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <utility>

namespace span::application {
namespace {

constexpr int kProtocolVersion = 1;
constexpr int kStartupRaceRetryMs = 3000;
constexpr int kAcknowledgementTimeoutMs = 1500;
constexpr int kListenStartTimeoutMs = 2000;
constexpr unsigned long kStopWaitMs = 2000;
constexpr int kConnectAttemptMs = 100;
constexpr int kConnectRetryPauseMs = 25;
constexpr qsizetype kMaximumRequestBytes = 64 * 1024;
constexpr qsizetype kRememberedRequestIds = 32;

QByteArray requestPayload(const QString &projectPath, const QString &requestId)
{
    return QJsonDocument(QJsonObject{
                             {QStringLiteral("version"), kProtocolVersion},
                             {QStringLiteral("projectPath"), projectPath},
                             {QStringLiteral("requestId"), requestId},
                         })
        .toJson(QJsonDocument::Compact)
        + '\n';
}

QByteArray responsePayload(bool accepted, const QString &error = {})
{
    return QJsonDocument(QJsonObject{
                             {QStringLiteral("version"), kProtocolVersion},
                             {QStringLiteral("accepted"), accepted},
                             {QStringLiteral("error"), error},
                         })
        .toJson(QJsonDocument::Compact)
        + '\n';
}

struct ListenResult final {
    std::mutex mutex;
    std::condition_variable cv;
    bool finished = false;
    bool listening = false;
    QString error;
};

}

class SingleInstanceAcceptWorker final : public QObject {
    Q_OBJECT

public:
    SingleInstanceAcceptWorker(QString endpoint, std::shared_ptr<ListenResult> result,
                               std::unique_ptr<span::platform::InstanceLock> primaryLock)
        : m_endpoint(std::move(endpoint)),
          m_result(std::move(result)),
          m_primaryLock(std::move(primaryLock)),
          m_server(new QLocalServer(this))
    {
        m_server->setSocketOptions(QLocalServer::UserAccessOption);
        connect(m_server, &QLocalServer::newConnection, this,
                &SingleInstanceAcceptWorker::acceptConnections);
    }

    void requestStop() { m_stopping.store(true, std::memory_order_release); }

    void startListening()
    {
        if (m_stopping.load(std::memory_order_acquire)) {
            {
                const std::lock_guard lock(m_result->mutex);
                m_result->listening = false;
                m_result->finished = true;
            }
            m_result->cv.notify_one();
            return;
        }
        QLocalServer::removeServer(m_endpoint);
        const bool ok = m_server->listen(m_endpoint);
        if (ok) {
            m_ownsEndpoint = true;
        }
        {
            const std::lock_guard lock(m_result->mutex);
            m_result->listening = ok;
            if (!ok) {
                m_result->error = m_server->errorString();
            }
            m_result->finished = true;
        }
        m_result->cv.notify_one();
    }

    void stopListening()
    {
        m_stopping.store(true, std::memory_order_release);
        for (QLocalSocket *socket : m_server->findChildren<QLocalSocket *>()) {
            socket->setProperty("requestProcessed", true);
            socket->disconnect(this);
            socket->abort();
        }
        if (m_server->isListening()) {
            m_server->close();
        }
        if (m_ownsEndpoint) {
            QLocalServer::removeServer(m_endpoint);
            m_ownsEndpoint = false;
        }
        if (m_primaryLock) {
            m_primaryLock->release();
        }
        thread()->quit();
    }

signals:
    void activationRequested(const QString &projectPath);

private:
    void acceptConnections()
    {
        while (QLocalSocket *socket = m_server->nextPendingConnection()) {
            if (m_stopping.load(std::memory_order_acquire)) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            const auto consumeRequest = [this, socket]() {
                if (socket->property("requestProcessed").toBool()) {
                    return;
                }
                if (m_stopping.load(std::memory_order_acquire)) {
                    socket->setProperty("requestProcessed", true);
                    socket->disconnect(this);
                    socket->abort();
                    socket->deleteLater();
                    return;
                }
                QByteArray payload = socket->property("requestBuffer").toByteArray();
                payload += socket->readAll();
                if (payload.size() > kMaximumRequestBytes) {
                    socket->setProperty("requestProcessed", true);
                    socket->write(responsePayload(
                        false, QStringLiteral("Activation request exceeds size limit.")));
                    socket->flush();
                    socket->disconnectFromServer();
                    return;
                }
                const qsizetype terminator = payload.indexOf('\n');
                if (terminator < 0) {
                    socket->setProperty("requestBuffer", payload);
                    return;
                }
                payload.truncate(terminator);
                socket->setProperty("requestProcessed", true);
                const auto respond = [socket](bool accepted, const QString &error = {}) {
                    socket->write(responsePayload(accepted, error));
                    socket->flush();
                    socket->disconnectFromServer();
                };
                QJsonParseError parseError;
                const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
                const QJsonObject object = document.object();
                if (parseError.error != QJsonParseError::NoError
                    || object.value(QStringLiteral("version")).toInt()
                           != kProtocolVersion) {
                    respond(false, QStringLiteral("Unsupported activation request."));
                    return;
                }
                const QString requestId =
                    object.value(QStringLiteral("requestId")).toString();
                if (!requestId.isEmpty() && m_recentRequestIds.contains(requestId)) {
                    respond(true);
                    return;
                }
                const QString requested =
                    object.value(QStringLiteral("projectPath")).toString();
                QString canonicalProject;
                if (!requested.isEmpty()) {
                    const QFileInfo info(requested);
                    if (!info.isAbsolute() || !info.exists() || !info.isDir()) {
                        respond(false, QStringLiteral("Requested project is not a directory."));
                        return;
                    }
                    canonicalProject = QDir::cleanPath(info.canonicalFilePath());
                }
                if (m_stopping.load(std::memory_order_acquire)) {
                    socket->disconnect(this);
                    socket->abort();
                    socket->deleteLater();
                    return;
                }
                emit activationRequested(canonicalProject);
                if (!requestId.isEmpty()) {
                    m_recentRequestIds.append(requestId);
                    if (m_recentRequestIds.size() > kRememberedRequestIds)
                        m_recentRequestIds.removeFirst();
                }
                respond(true);
            };
            connect(socket, &QLocalSocket::readyRead, this, consumeRequest);
            connect(socket, &QLocalSocket::disconnected, this, [socket, consumeRequest]() {
                consumeRequest();
                socket->deleteLater();
            });
            QTimer::singleShot(0, this, [guarded = QPointer<QLocalSocket>(socket), consumeRequest]() {
                if (guarded) {
                    consumeRequest();
                }
            });
        }
    }

    QString m_endpoint;
    std::shared_ptr<ListenResult> m_result;
    std::unique_ptr<span::platform::InstanceLock> m_primaryLock;
    QLocalServer *m_server = nullptr;
    bool m_ownsEndpoint = false;
    std::atomic_bool m_stopping{false};
    QStringList m_recentRequestIds;
};

SingleInstanceRouter::SingleInstanceRouter(QObject *parent, QString endpointOverride)
    : QObject(parent)
{
    if (!endpointOverride.isEmpty()) {
        m_endpointName = std::move(endpointOverride);
    } else {
        const QByteArray identity =
            (span::core::ProductPaths::root().toLower()
             + QLatin1Char('|')
             + span::core::productImageName().toLower()
             + QStringLiteral("|v%1").arg(kProtocolVersion))
                .toUtf8();
        const QByteArray digest =
            QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex().left(32);
        m_endpointName = QStringLiteral("SpanTui-app-%1").arg(QString::fromLatin1(digest));
    }
}

SingleInstanceRouter::~SingleInstanceRouter()
{
    stopPrimary();
}

QString SingleInstanceRouter::endpointName() const
{
    return m_endpointName;
}

void SingleInstanceRouter::stopPrimary()
{
    m_primaryListening.store(false, std::memory_order_release);
    if (!m_acceptThread) {
        return;
    }
    SingleInstanceAcceptWorker *worker = std::exchange(m_acceptWorker, nullptr);
    std::unique_ptr<QThread> acceptThread = std::move(m_acceptThread);
    if (worker) {
        worker->requestStop();
        disconnect(worker, nullptr, this, nullptr);
        if (!QMetaObject::invokeMethod(worker, &SingleInstanceAcceptWorker::stopListening, Qt::QueuedConnection)) {
            acceptThread->quit();
        }
    } else {
        acceptThread->quit();
    }
    if (acceptThread->isRunning() && !acceptThread->wait(kStopWaitMs)) {
        acceptThread->quit();
        acceptThread->wait();
    }
}

SingleInstanceRouter::PrimaryOutcome SingleInstanceRouter::becomePrimary(QString *errorMessage)
{
    if (m_acceptThread) {
        return m_primaryListening.load(std::memory_order_acquire) ? PrimaryOutcome::Listening
                                                                  : PrimaryOutcome::ListenFailed;
    }

    // Windows QLocalServer::listen lacks FILE_FLAG_FIRST_PIPE_INSTANCE;
    // named lock enforces primary exclusivity and guards stale-endpoint removal.
    auto primaryLock = std::make_unique<span::platform::InstanceLock>();
    if (!primaryLock->tryAcquire(m_endpointName)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Another instance owns the single-instance endpoint.");
        }
        return PrimaryOutcome::LockHeld;
    }

    // Dedicated accept thread handles activations during cold-start before exec().
    const auto result = std::make_shared<ListenResult>();
    m_acceptThread = std::make_unique<QThread>();
    m_acceptWorker = new SingleInstanceAcceptWorker(span::platform::localEndpointAddress(m_endpointName), result,
                                                    std::move(primaryLock));
    m_acceptWorker->moveToThread(m_acceptThread.get());
    connect(m_acceptThread.get(), &QThread::started, m_acceptWorker, &SingleInstanceAcceptWorker::startListening);
    connect(m_acceptThread.get(), &QThread::finished, m_acceptWorker, &QObject::deleteLater);
    connect(m_acceptWorker, &SingleInstanceAcceptWorker::activationRequested,
            this, &SingleInstanceRouter::activationRequested);

    m_acceptThread->start();

    bool listening = false;
    QString listenError;
    {
        std::unique_lock lock(result->mutex);
        result->cv.wait_for(lock, std::chrono::milliseconds(kListenStartTimeoutMs),
                            [&result]() { return result->finished; });
        listening = result->listening;
        listenError = result->error;
    }

    if (listening) {
        m_primaryListening.store(true, std::memory_order_release);
        return PrimaryOutcome::Listening;
    }

    stopPrimary();
    if (errorMessage) {
        *errorMessage = listenError.isEmpty()
                            ? QStringLiteral("Failed to listen for single-instance activations.")
                            : listenError;
    }
    return PrimaryOutcome::ListenFailed;
}

SingleInstanceRouter::ForwardOutcome SingleInstanceRouter::forward(
    const QString &projectPath, const QString &requestId, int retryWindowMs,
    QString *errorMessage)
{
    QLocalSocket socket;
    QElapsedTimer retryWindow;
    retryWindow.start();
    do {
        socket.abort();
        socket.connectToServer(span::platform::localEndpointAddress(m_endpointName), QIODevice::ReadWrite);
        const int remaining = qMax(1, retryWindowMs - int(retryWindow.elapsed()));
        if (socket.waitForConnected(qMin(kConnectAttemptMs, remaining))) {
            break;
        }
        if (retryWindow.elapsed() < retryWindowMs) {
            QThread::msleep(kConnectRetryPauseMs);
        }
    } while (retryWindow.elapsed() < retryWindowMs);
    if (socket.state() != QLocalSocket::ConnectedState) {
        if (errorMessage) {
            *errorMessage = socket.errorString();
        }
        return ForwardOutcome::Unreachable;
    }
    // Skip waitForBytesWritten(): on Windows it returns false for synchronous writes.
    const QByteArray payload = requestPayload(projectPath, requestId);
    if (socket.write(payload) != payload.size()) {
        if (errorMessage) {
            *errorMessage = socket.errorString();
        }
        return ForwardOutcome::Unreachable;
    }

    QByteArray response;
    QElapsedTimer acknowledgementWindow;
    acknowledgementWindow.start();
    while (!response.contains('\n')
           && acknowledgementWindow.elapsed() < kAcknowledgementTimeoutMs) {
        response += socket.readAll();
        if (response.contains('\n')) {
            break;
        }
        if (socket.state() != QLocalSocket::ConnectedState
            && socket.bytesAvailable() == 0) {
            // Break immediately on peer disconnect instead of spinning the GUI thread until timeout.
            break;
        }
        const int remaining =
            kAcknowledgementTimeoutMs - int(acknowledgementWindow.elapsed());
        if (remaining <= 0
            || !socket.waitForReadyRead(qMax(1, remaining))) {
            if (socket.state() != QLocalSocket::ConnectedState
                && socket.bytesAvailable() == 0) {
                break;
            }
        }
    }
    const qsizetype terminator = response.indexOf('\n');
    if (terminator < 0) {
        if (errorMessage) {
            errorMessage->clear();
        }
        return ForwardOutcome::Unacknowledged;
    }
    response.truncate(terminator);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(response, &parseError);
    const QJsonObject object = document.object();
    if (parseError.error != QJsonParseError::NoError
        || object.value(QStringLiteral("version")).toInt() != kProtocolVersion) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "Primary instance returned an unsupported activation response.");
        }
        return ForwardOutcome::Rejected;
    }
    if (!object.value(QStringLiteral("accepted")).toBool()) {
        if (errorMessage) {
            *errorMessage = object.value(QStringLiteral("error")).toString(
                QStringLiteral("Primary instance rejected the activation request."));
        }
        return ForwardOutcome::Rejected;
    }
    if (errorMessage) {
        errorMessage->clear();
    }
    return ForwardOutcome::Accepted;
}

SingleInstanceRouter::StartResult SingleInstanceRouter::startOrForward(
    const QString &projectPath, QString *errorMessage)
{
    const PrimaryOutcome primary = becomePrimary(errorMessage);
    if (primary == PrimaryOutcome::Listening) {
        if (errorMessage) {
            errorMessage->clear();
        }
        return StartResult::Primary;
    }
    if (primary == PrimaryOutcome::ListenFailed) {
        return StartResult::Failed;
    }

    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const ForwardOutcome forwarded = forward(projectPath, requestId, kStartupRaceRetryMs, errorMessage);
    if (forwarded == ForwardOutcome::Accepted) {
        return StartResult::Forwarded;
    }
    if (forwarded == ForwardOutcome::Rejected) {
        return StartResult::Rejected;
    }
    if (forwarded == ForwardOutcome::Unacknowledged) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "Primary instance did not acknowledge the activation request.");
        }
        return StartResult::Failed;
    }

    // Handle the race where the previous primary released the lock right after our first tryAcquire.
    QString retryError;
    if (becomePrimary(&retryError) == PrimaryOutcome::Listening) {
        if (errorMessage) {
            errorMessage->clear();
        }
        return StartResult::Primary;
    }
    if (errorMessage && errorMessage->isEmpty()) {
        *errorMessage = retryError.isEmpty() ? QStringLiteral("Cannot acquire single-instance endpoint.") : retryError;
    }
    return StartResult::Failed;
}

}

#include "single_instance_router.moc"
