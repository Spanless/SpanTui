#include "application/single_instance_router.h"

#include "core/product_identity.h"
#include "core/product_paths.h"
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
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <memory>
#include <mutex>
#include <utility>

namespace span::application {
namespace {

constexpr int kProtocolVersion = 1;
constexpr int kInitialProbeMs = 100;
constexpr int kStartupRaceRetryMs = 3000;
constexpr int kAcknowledgementTimeoutMs = 1500;
constexpr int kListenStartTimeoutMs = 2000;
constexpr int kListenStartPollMs = 5;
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
    std::atomic_bool finished{false};
    std::atomic_bool listening{false};
    std::mutex errorMutex;
    QString error;
};

}

class SingleInstanceAcceptWorker final : public QObject {
    Q_OBJECT

public:
    SingleInstanceAcceptWorker(QString endpoint, std::shared_ptr<ListenResult> result)
        : m_endpoint(std::move(endpoint)),
          m_result(std::move(result)),
          m_server(new QLocalServer(this))
    {
        m_server->setSocketOptions(QLocalServer::UserAccessOption);
        connect(m_server, &QLocalServer::newConnection, this,
                &SingleInstanceAcceptWorker::acceptConnections);
    }

    void startListening()
    {
        QLocalServer::removeServer(m_endpoint);
        if (m_server->listen(m_endpoint)) {
            m_ownsEndpoint = true;
            m_result->listening.store(true, std::memory_order_release);
        } else {
            {
                const std::lock_guard lock(m_result->errorMutex);
                m_result->error = m_server->errorString();
            }
            m_result->listening.store(false, std::memory_order_release);
        }
        m_result->finished.store(true, std::memory_order_release);
    }

    void stopListening()
    {
        if (m_server->isListening()) {
            m_server->close();
        }
        if (m_ownsEndpoint) {
            QLocalServer::removeServer(m_endpoint);
            m_ownsEndpoint = false;
        }
        thread()->quit();
    }

signals:
    void activationRequested(const QString &projectPath);

private:
    void acceptConnections()
    {
        while (QLocalSocket *socket = m_server->nextPendingConnection()) {
            const auto consumeRequest = [this, socket]() {
                if (socket->property("requestProcessed").toBool()) {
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
                if (!requested.isEmpty()) {
                    const QFileInfo info(requested);
                    if (!info.isAbsolute() || !info.exists() || !info.isDir()) {
                        respond(false, QStringLiteral("Requested project is not a directory."));
                        return;
                    }
                    emit activationRequested(QDir::cleanPath(info.canonicalFilePath()));
                } else {
                    emit activationRequested(QString());
                }
                if (!requestId.isEmpty()) {
                    m_recentRequestIds.append(requestId);
                    if (m_recentRequestIds.size() > kRememberedRequestIds)
                        m_recentRequestIds.removeFirst();
                }
                respond(true);
            };
            connect(socket, &QLocalSocket::readyRead, socket, consumeRequest);
            connect(socket, &QLocalSocket::disconnected, socket,
                    [socket, consumeRequest]() {
                        consumeRequest();
                        socket->deleteLater();
                    });
            QTimer::singleShot(0, socket, consumeRequest);
        }
    }

    QString m_endpoint;
    std::shared_ptr<ListenResult> m_result;
    QLocalServer *m_server = nullptr;
    bool m_ownsEndpoint = false;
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
    m_primaryLock.release();
    if (!m_acceptThread) {
        return;
    }
    SingleInstanceAcceptWorker *worker = std::exchange(m_acceptWorker, nullptr);
    QThread *acceptThread = std::exchange(m_acceptThread, nullptr);
    disconnect(worker, nullptr, this, nullptr);
    acceptThread->setParent(nullptr);
    connect(acceptThread, &QThread::finished, worker, &QObject::deleteLater);
    connect(acceptThread, &QThread::finished, acceptThread, &QObject::deleteLater);
    if (!QMetaObject::invokeMethod(worker, &SingleInstanceAcceptWorker::stopListening,
                                   Qt::QueuedConnection)) {
        // Never destroy thread-affine server objects from GUI thread after accept thread stops.
        acceptThread->quit();
    }
}

bool SingleInstanceRouter::becomePrimary(QString *errorMessage)
{
    if (m_acceptThread) {
        return m_primaryListening.load(std::memory_order_acquire);
    }

    // Windows QLocalServer::listen lacks FILE_FLAG_FIRST_PIPE_INSTANCE;
    // named lock enforces primary exclusivity and guards stale-endpoint removal.
    if (!m_primaryLock.tryAcquire(m_endpointName)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Another instance owns the single-instance endpoint.");
        }
        return false;
    }

    // Dedicated accept thread handles activations during cold-start before exec().
    const auto result = std::make_shared<ListenResult>();
    m_acceptThread = new QThread(this);
    m_acceptWorker = new SingleInstanceAcceptWorker(span::platform::localEndpointAddress(m_endpointName), result);
    m_acceptWorker->moveToThread(m_acceptThread);
    connect(m_acceptThread, &QThread::started, m_acceptWorker,
            &SingleInstanceAcceptWorker::startListening);
    connect(m_acceptWorker, &SingleInstanceAcceptWorker::activationRequested,
            this, &SingleInstanceRouter::activationRequested);

    m_acceptThread->start();

    QElapsedTimer wait;
    wait.start();
    while (!result->finished.load(std::memory_order_acquire) && wait.elapsed() < kListenStartTimeoutMs) {
        QThread::msleep(kListenStartPollMs);
    }

    if (result->listening.load(std::memory_order_acquire)) {
        m_primaryListening.store(true, std::memory_order_release);
        return true;
    }

    QString listenError;
    {
        const std::lock_guard lock(result->errorMutex);
        listenError = result->error;
    }
    stopPrimary();
    if (errorMessage) {
        *errorMessage = listenError.isEmpty()
                            ? QStringLiteral("Failed to listen for single-instance activations.")
                            : listenError;
    }
    return false;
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
    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const ForwardOutcome first =
        forward(projectPath, requestId, kInitialProbeMs, errorMessage);
    if (first == ForwardOutcome::Accepted) {
        return StartResult::Forwarded;
    }
    if (first == ForwardOutcome::Rejected) {
        return StartResult::Rejected;
    }
    if (first == ForwardOutcome::Unacknowledged) {
        const ForwardOutcome ackRetry =
            forward(projectPath, requestId, kStartupRaceRetryMs, errorMessage);
        if (ackRetry == ForwardOutcome::Accepted) {
            return StartResult::Forwarded;
        }
        if (ackRetry == ForwardOutcome::Rejected) {
            return StartResult::Rejected;
        }
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "Primary instance did not acknowledge the activation request.");
        }
        return StartResult::Failed;
    }

    if (becomePrimary(errorMessage)) {
        return StartResult::Primary;
    }

    const ForwardOutcome retry =
        forward(projectPath, requestId, kStartupRaceRetryMs, errorMessage);
    if (retry == ForwardOutcome::Accepted) {
        return StartResult::Forwarded;
    }
    if (retry == ForwardOutcome::Rejected) {
        return StartResult::Rejected;
    }
    if (retry == ForwardOutcome::Unacknowledged) {
        if (errorMessage) {
            *errorMessage = QStringLiteral(
                "Primary instance did not acknowledge the activation request.");
        }
        return StartResult::Failed;
    }
    if (errorMessage && errorMessage->isEmpty()) {
        *errorMessage = QStringLiteral("Cannot acquire single-instance endpoint.");
    }
    return StartResult::Failed;
}

}

#include "single_instance_router.moc"
