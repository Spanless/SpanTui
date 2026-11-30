#pragma once

#include "core/operation_outcome.h"

#include <QObject>
#include <QProcess>
#include <QStringList>

#include <functional>

class GitWorktreeCommands final : public QObject {
    Q_OBJECT

public:
    using Completion = std::function<void(bool ok, const QString &error)>;
    using BranchCompletion = std::function<void(const QStringList &branches, const QString &current)>;

    explicit GitWorktreeCommands(QObject *parent = nullptr);
    ~GitWorktreeCommands() override;

    bool busy() const;

    bool add(const QString &repository, const QString &branch, const QString &base, const QString &path,
             Completion completion);
    bool remove(const QString &repository, const QString &path, bool force, Completion completion);
    void listBranches(const QString &repository, BranchCompletion completion);

    static QStringList parseBranches(const QByteArray &output, QString *current);

signals:
    void busyChanged();
    void progressStarted(const QString &title);
    void progressChanged(qreal fraction, const QString &detail);
    void progressFinished(span::core::OperationOutcome outcome, const QString &detail);

private:
    bool startWrite(const QString &repository, const QStringList &arguments, const QString &title,
                    Completion completion);

    QProcess *m_write = nullptr;
};
