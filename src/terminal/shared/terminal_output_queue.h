#pragma once

#include <QByteArray>
#include <QMutex>
#include <QWaitCondition>

#include <deque>
#include <functional>

namespace span::terminal {
class TerminalOutputQueue final {
public:
    bool open();
    void close();
    // Callback must be non-blocking and never re-enter this queue.
    void setWakeCallback(std::function<void()> wakeWorker);
    void clearWakeCallback();
    bool append(const QByteArray &bytes, bool endsWrite = true);
    bool take(QByteArray *bytes, qsizetype maximumBytes, bool *endsWrite = nullptr);
    bool finishWake();
    qsizetype size() const;

private:
    mutable QMutex m_mutex;
    QWaitCondition m_spaceAvailable;
    QByteArray m_pending;
    qsizetype m_pendingOffset = 0;
    std::deque<quint64> m_writeEnds;
    quint64 m_appendedBytes = 0;
    quint64 m_takenBytes = 0;
    std::function<void()> m_wakeWorker;
    bool m_accepting = false;
    bool m_wakeScheduled = false;
};

} // namespace span::terminal
