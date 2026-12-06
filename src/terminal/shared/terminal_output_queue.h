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
    // Invoked outside queue lock when draining clears backpressure.
    void setSpaceCallback(std::function<void()> onSpaceAvailable);
    void clearSpaceCallback();
    bool append(const QByteArray &bytes, bool endsWrite = true);
    bool tryAppend(const QByteArray &bytes, bool endsWrite = true, bool *backpressured = nullptr);
    bool isBackpressured() const;
    bool take(QByteArray *bytes, qsizetype maximumBytes, bool *endsWrite = nullptr);
    bool finishWake();
    qsizetype size() const;

private:
    struct Chunk {
        QByteArray data;
        qsizetype offset = 0;
    };

    mutable QMutex m_mutex;
    QWaitCondition m_spaceAvailable;
    std::deque<Chunk> m_chunks;
    qsizetype m_pendingBytes = 0;
    std::deque<quint64> m_writeEnds;
    quint64 m_appendedBytes = 0;
    quint64 m_takenBytes = 0;
    std::function<void()> m_wakeWorker;
    std::function<void()> m_spaceCallback;
    bool m_accepting = false;
    bool m_wakeScheduled = false;
    bool m_backpressured = false;
};

} // namespace span::terminal
