#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

namespace span::terminal {

enum class PathQuoting {
    Posix,
    PowerShell,
    Cmd,
    Wsl,
    Remote,
};

PathQuoting pathQuotingForCommandLine(const QString &commandLine);

QString quotePath(const QString &path, PathQuoting quoting);

QString pastePaths(const QStringList &paths, PathQuoting quoting);

enum class ClipboardPasteKind { Nothing, Files, Text, Image };
ClipboardPasteKind classifyClipboard(bool hasLocalFiles, bool hasText, bool hasImage);

struct StagedFile {
    QString path;
    QDateTime modified;
};

QStringList expiredStagedFiles(QVector<StagedFile> files, const QDateTime &now, qint64 maxAgeSeconds, int maxFiles);

bool isTransientFile(const QString &path);

QString pasteStagingDirectory();

QString stagePastedImage(const QByteArray &png, const QString &directory, const QDateTime &now,
                         QString *error = nullptr);

QString stageDroppedFile(const QString &path, const QString &directory, const QDateTime &now);

} // namespace span::terminal
