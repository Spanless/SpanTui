#pragma once

#include "remote/remote_constants.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace span::remote {

struct RemoteFileEntry {
    QString name;
    QString path;
    bool isDir = false;
    bool isLink = false;
    qint64 size = 0;
    qint64 modifiedSecs = 0;
    QString sizeText;
    QString modifiedText;
    QString permissions;
    QString owner;
    QString group;
};

struct RemoteListing {
    QString directory;
    QVector<RemoteFileEntry> entries;
};

QString remoteHomeScript();
QString remoteListScript(const QString &directory);
QString remoteMakeDirectoryScript(const QString &path);
QString remoteCreateFileScript(const QString &path);
QString remoteRenameScript(const QString &from, const QString &to);
QString remoteRemoveScript(const QStringList &paths);

bool parseRemoteListing(const QByteArray &payload, RemoteListing *listing);

QString remoteParentPath(const QString &path);
QString remoteChildPath(const QString &directory, const QString &name);
bool isValidRemoteName(const QString &name);
bool isRemovableRemotePath(const QString &path);
QString normalizeRemotePath(const QString &path);

} // namespace span::remote
