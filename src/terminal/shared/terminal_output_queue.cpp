#include "terminal/shared/terminal_output_queue.h"

#include "terminal/terminal_constants.h"

#include <QMutexLocker>
#include <algorithm>
#include <cstring>
#include <utility>

namespace span::terminal {

namespace {
constexpr qsizetype kOutputQueueLowWaterBytes = kOutputQueueMaximumBytes / 2;
}

bool TerminalOutputQueue::open()
{
    QMutexLocker locker(&m_mutex);
    m_accepting = true;
    if (m_pendingBytes > 0 && !m_wakeScheduled) {
        m_wakeScheduled = true;
        return true;
    }
    return false;
}

void TerminalOutputQueue::close()
{
    QMutexLocker locker(&m_mutex);
    m_accepting = false;
    m_backpressured = false;
    m_spaceAvailable.wakeAll();
}

void TerminalOutputQueue::setWakeCallback(std::function<void()> wakeWorker)
{
    QMutexLocker locker(&m_mutex);
    m_wakeWorker = std::move(wakeWorker);
}

void TerminalOutputQueue::clearWakeCallback()
{
    QMutexLocker locker(&m_mutex);
    m_wakeWorker = {};
}

void TerminalOutputQueue::setSpaceCallback(std::function<void()> onSpaceAvailable)
{
    QMutexLocker locker(&m_mutex);
    m_spaceCallback = std::move(onSpaceAvailable);
}

void TerminalOutputQueue::clearSpaceCallback()
{
    QMutexLocker locker(&m_mutex);
    m_spaceCallback = {};
}

bool TerminalOutputQueue::append(const QByteArray &bytes, bool endsWrite)
{
    if (bytes.isEmpty()) {
        return true;
    }

    qsizetype offset = 0;
    while (offset < bytes.size()) {
        QMutexLocker locker(&m_mutex);
        while (m_accepting && m_pendingBytes >= kOutputQueueMaximumBytes) {
            m_spaceAvailable.wait(&m_mutex);
        }
        if (!m_accepting) {
            return false;
        }
        const qsizetype available = kOutputQueueMaximumBytes - m_pendingBytes;
        const qsizetype remaining = bytes.size() - offset;
        const qsizetype count = std::min(available, remaining);
        if (offset == 0 && count == bytes.size()) {
            m_chunks.push_back({bytes, 0});
        } else {
            m_chunks.push_back({QByteArray(bytes.constData() + offset, count), 0});
        }
        m_pendingBytes += count;
        offset += count;
        m_appendedBytes += quint64(count);
        // Record boundary under same lock as final bytes so consumers never miss it.
        if (endsWrite && offset == bytes.size()) m_writeEnds.push_back(m_appendedBytes);
        if (!m_wakeScheduled) {
            m_wakeScheduled = true;
            if (m_wakeWorker) {
                m_wakeWorker();
            }
        }
    }
    return true;
}

bool TerminalOutputQueue::tryAppend(const QByteArray &bytes, bool endsWrite, bool *backpressured)
{
    if (backpressured) *backpressured = false;
    if (bytes.isEmpty()) {
        return true;
    }

    QMutexLocker locker(&m_mutex);
    if (!m_accepting) {
        return false;
    }
    m_chunks.push_back({bytes, 0});
    m_pendingBytes += bytes.size();
    m_appendedBytes += quint64(bytes.size());
    if (endsWrite) m_writeEnds.push_back(m_appendedBytes);
    if (m_pendingBytes >= kOutputQueueMaximumBytes) {
        m_backpressured = true;
        if (backpressured) *backpressured = true;
    }
    if (!m_wakeScheduled) {
        m_wakeScheduled = true;
        if (m_wakeWorker) {
            m_wakeWorker();
        }
    }
    return true;
}

bool TerminalOutputQueue::isBackpressured() const
{
    QMutexLocker locker(&m_mutex);
    return m_backpressured;
}

bool TerminalOutputQueue::take(QByteArray *bytes, qsizetype maximumBytes, bool *endsWrite)
{
    if (!bytes || maximumBytes <= 0) {
        return false;
    }
    std::function<void()> onSpaceAvailable;
    {
        QMutexLocker locker(&m_mutex);
        if (m_pendingBytes <= 0) {
            return false;
        }
        qsizetype count = std::min(maximumBytes, m_pendingBytes);
        if (!m_writeEnds.empty()) {
            count = qsizetype(std::min<quint64>(quint64(count), m_writeEnds.front() - m_takenBytes));
        }

        Chunk &front = m_chunks.front();
        const qsizetype frontAvailable = front.data.size() - front.offset;
        if (front.offset == 0 && count == frontAvailable) {
            *bytes = std::move(front.data);
            m_chunks.pop_front();
        } else if (count <= frontAvailable) {
            *bytes = QByteArray(front.data.constData() + front.offset, count);
            front.offset += count;
            if (front.offset == front.data.size()) {
                m_chunks.pop_front();
            }
        } else {
            bytes->resize(count);
            char *dst = bytes->data();
            qsizetype remaining = count;
            while (remaining > 0) {
                Chunk &chunk = m_chunks.front();
                const qsizetype available = chunk.data.size() - chunk.offset;
                const qsizetype copyBytes = std::min(remaining, available);
                std::memcpy(dst, chunk.data.constData() + chunk.offset, size_t(copyBytes));
                dst += copyBytes;
                remaining -= copyBytes;
                chunk.offset += copyBytes;
                if (chunk.offset == chunk.data.size()) {
                    m_chunks.pop_front();
                }
            }
        }

        m_pendingBytes -= count;
        m_takenBytes += quint64(count);
        const bool atWriteEnd = !m_writeEnds.empty() && m_writeEnds.front() == m_takenBytes;
        if (atWriteEnd) m_writeEnds.pop_front();
        if (endsWrite) *endsWrite = atWriteEnd;
        if (m_backpressured && m_pendingBytes <= kOutputQueueLowWaterBytes) {
            m_backpressured = false;
            onSpaceAvailable = m_spaceCallback;
        }
        m_spaceAvailable.wakeAll();
    }
    if (onSpaceAvailable) {
        onSpaceAvailable();
    }
    return true;
}

bool TerminalOutputQueue::finishWake()
{
    QMutexLocker locker(&m_mutex);
    m_wakeScheduled = false;
    if (m_pendingBytes > 0) {
        m_wakeScheduled = true;
        return true;
    }
    return false;
}

qsizetype TerminalOutputQueue::size() const
{
    QMutexLocker locker(&m_mutex);
    return m_pendingBytes;
}

} // namespace span::terminal
