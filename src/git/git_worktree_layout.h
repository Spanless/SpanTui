#pragma once

#include <QList>
#include <QString>

namespace span::git {

struct LinkedWorktree {
    QString path;
    QString branch;
};

QString mainWorktreeOf(const QString &folder);

QList<LinkedWorktree> linkedWorktreesOf(const QString &mainWorktree);

QString headLabelOf(const QString &folder);

bool isWorktreeRoot(const QString &folder);

bool isValidBranchName(const QString &name);

}
