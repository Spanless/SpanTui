#pragma once

#include "core/operation_outcome.h"

#include <QList>
#include <QObject>
#include <QProcess>
#include <QStringList>

#include <functional>

class GitLaneScheduler final : public QObject {
    Q_OBJECT

public:
    enum class Lane : int { History = 0, Status, Diff, Peek, DiffBody, Probe, Count };
    Q_ENUM(Lane)

    using Completion = std::function<void(bool, const QByteArray &, const QByteArray &)>;
    using FailureDetail = std::function<QString(const QByteArray &)>;

    explicit GitLaneScheduler(FailureDetail failureDetail);
    ~GitLaneScheduler() override;

    static Lane laneForOperation(const QString &operation);
    static const QProcessEnvironment &environment();

    bool run(const QString &directory, const QStringList &arguments,
             const QString &operation, Completion completion, bool reportBusy);
    void invalidateResults();
    bool cancelAll();
    void reset();

    quint64 generation() const;
    bool busy() const;
    bool laneBusy(Lane lane) const;
    QString laneOperation(Lane lane) const;
    bool laneRunning(Lane lane) const;
    bool anyLaneRunning() const;
    bool refreshQueued() const;
    bool outputLimitExceeded(Lane lane) const;

    void setLaneBusy(Lane lane, bool value, const QString &operation = {});
    void finishLaneTask(Lane lane, const QString &operation,
                        span::core::OperationOutcome outcome, const QString &detail = {});

signals:
    void busyChanged();
    void taskStarted(const QString &operation);
    void taskFinished(const QString &operation, span::core::OperationOutcome outcome,
                      const QString &detail);
    void errorReported(const QString &message);
    void requestSuperseded(GitLaneScheduler::Lane lane);
    void staleLaneFinished(GitLaneScheduler::Lane lane);

private:
    struct PendingGit {
        QString directory;
        QStringList arguments;
        QString operation;
        Completion completion;
        bool reportBusy = true;
    };

    struct LaneState {
        QProcess process;
        Completion completion;
        QList<PendingGit> queue;
        QByteArray stdoutBytes;
        QByteArray stderrBytes;
        QString operation;
        QString runningOperation;
        bool busy = false;
        bool reportBusy = false;
        bool cancelRequested = false;
        bool superseded = false;
        bool outputLimitExceeded = false;
        qsizetype outputLimit = 16 * 1024 * 1024;
        quint64 processGeneration = 0;
    };

    struct OperationTraits {
        Lane lane = Lane::Status;
        const char *kind = nullptr;
        bool ownsBusy = false;
    };
    static OperationTraits operationTraits(const QString &operation);
    static QString supersedeKey(const QString &operation);
    static bool completionOwnsBusy(const QString &operation);

    LaneState &laneState(Lane lane);
    const LaneState &laneState(Lane lane) const;
    void wireLane(Lane lane);
    bool startProcess(Lane lane, const QString &directory, const QStringList &arguments,
                      const QString &operation, Completion completion, bool reportBusy);
    bool enqueue(Lane lane, const QString &directory, const QStringList &arguments,
                 const QString &operation, Completion completion, bool reportBusy);
    void finishLane(Lane lane, int exitCode, QProcess::ExitStatus status);
    void failStart(Lane lane);
    void startNextQueued(Lane lane);
    void dropQueue(Lane lane, const QString &message);
    static void releaseBuffers(LaneState &lane);
    void settleSupersededBusy(Lane lane);
    void emitLaneProgressFinished(Lane lane, const QString &operation,
                                  span::core::OperationOutcome outcome, const QString &detail);
    void laneBusyStateChanged();

    FailureDetail m_failureDetail;
    LaneState m_lanes[int(Lane::Count)];
    bool m_busy = false;
    quint64 m_generation = 0;
};
