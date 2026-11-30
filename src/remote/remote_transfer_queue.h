#pragma once

#include "core/operation_outcome.h"

#include <QHash>
#include <QObject>
#include <QQueue>
#include <QStringList>

class QProcess;

namespace span::remote {

class RemoteTransferQueue final : public QObject {
    Q_OBJECT

public:
    enum class Direction {
        Upload,
        Download,
    };
    Q_ENUM(Direction)

    explicit RemoteTransferQueue(QObject *parent = nullptr);
    ~RemoteTransferQueue() override;

    void setLaunch(const QString &program, const QStringList &arguments,
                   const QHash<QString, QString> &environment);
    void enqueue(Direction direction, const QStringList &sources,
                 const QString &destination);
    bool busy() const { return m_process != nullptr; }

    static QByteArray batchScript(Direction direction, const QStringList &sources,
                                  const QString &destination);

signals:
    void progressStarted(const QString &title);
    void progressChanged(qreal fraction, const QString &detail);
    void progressFinished(span::core::OperationOutcome outcome, const QString &detail);
    void transferFinished(span::remote::RemoteTransferQueue::Direction direction,
                          const QString &destination, bool succeeded,
                          const QString &message);

private:
    struct Launch {
        QString program;
        QStringList arguments;
        QHash<QString, QString> environment;
    };
    struct Job {
        Direction direction = Direction::Upload;
        QStringList sources;
        QString destination;
        Launch launch;
    };

    void startNext();
    void finishCurrent(bool succeeded, const QString &message);

    Launch m_launch;
    QQueue<Job> m_jobs;
    Job m_current;
    QProcess *m_process = nullptr;
    QByteArray m_output;
};

} // namespace span::remote
