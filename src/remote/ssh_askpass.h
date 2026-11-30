#pragma once

#include "remote/remote_constants.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>

class QLocalServer;
class QLocalSocket;

namespace span::remote {

enum class SshPromptKind {
    Password = 0,
    Passphrase,
    HostKey,
    Text,
    Secret,
};

SshPromptKind classifySshPrompt(const QString &prompt);
bool isLaunchedSsh(quint32 sshPid, quint32 ownerPid);

bool isAskpassInvocation(int argc);
int runAskpassClient(int argc, char **argv);
bool exchangeAskpassPrompt(const QString &pipeName, const QString &token,
                           quint32 parentProcessId, const QString &prompt,
                           QString *answer);

class SshAskpassBroker final : public QObject {
    Q_OBJECT

public:
    explicit SshAskpassBroker(QObject *parent = nullptr);
    ~SshAskpassBroker() override;

    bool listen(QString *error = nullptr);
    QString listenError() const;
    QString pipeName() const;
    void setAskpassProgram(const QString &program);

    QString issueToken(const QString &hostId);
    void revokeToken(const QString &token);
    QHash<QString, QString> environment(const QString &token) const;

    void respond(quint64 requestId, bool accepted, const QString &answer);

signals:
    void promptRequested(quint64 requestId, const QString &hostId,
                         const QString &prompt, int kind, int attempt, bool launched);
    void promptAbandoned(quint64 requestId);

private:
    struct Pending {
        QPointer<QLocalSocket> socket;
    };

    void acceptConnection();
    void readRequest(QLocalSocket *socket);
    void refuse(QLocalSocket *socket);

    QLocalServer *m_server = nullptr;
    QString m_program;
    QString m_listenError;
    QHash<QString, QString> m_hostByToken;
    QHash<QString, int> m_attempts;
    QHash<quint64, Pending> m_pending;
    quint64 m_nextRequestId = 1;
};

} // namespace span::remote
