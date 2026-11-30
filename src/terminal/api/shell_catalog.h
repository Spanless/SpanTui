#pragma once

#include <QString>
#include <QVector>

namespace span::terminal {

struct ShellCandidate {
    QString id;
    QString name;
    QString executable;
    QString icon;
    QString arguments;
};

QVector<ShellCandidate> detectShells(const QString &gitExecutable = {});

QString shellCommandLine(const QString &executable, const QString &arguments);

} // namespace span::terminal
