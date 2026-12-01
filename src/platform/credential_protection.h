#pragma once

#include <QByteArray>
#include <QString>

namespace span::platform::credentials {

QByteArray protectSecret(const QString &secret);
QString unprotectSecret(const QByteArray &blob, bool *ok = nullptr);

bool writeOwnerOnlyFile(const QString &path, const QByteArray &data, QString *error);
bool replaceFile(const QString &from, const QString &to, QString *error);
bool makeOwnerOnlyDirectory(const QString &path, QString *error);

} // namespace span::platform::credentials
