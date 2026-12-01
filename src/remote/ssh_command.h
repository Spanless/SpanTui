#pragma once

#include <QString>
#include <QStringList>

namespace span::remote {

struct SshEndpoint {
    QString host;
    int port = 22;
    QString user;
    QString identityFile;
};

enum class EndpointError {
    None,
    Host,
    Port,
    User,
    IdentityFile,
};

EndpointError checkEndpoint(const SshEndpoint &endpoint);

QString sshExecutable();
QString sftpExecutable();

QStringList sshTerminalArguments(const SshEndpoint &endpoint);
QStringList sshShellArguments(const SshEndpoint &endpoint);
QStringList sftpBatchArguments(const SshEndpoint &endpoint);

QString windowsCommandLine(const QString &program, const QStringList &arguments);
QString posixSplitCommandLine(const QString &program, const QStringList &arguments);
QString shellQuote(const QString &value);
QString sftpQuote(const QString &value);

} // namespace span::remote
