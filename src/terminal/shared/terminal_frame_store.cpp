#include "terminal/shared/terminal_frame_store.h"

#include <QMutexLocker>
#include <utility>

namespace span::terminal {
bool TerminalFrameStore::publish(TerminalFrameSnapshot snapshot) {
    std::shared_ptr<const TerminalFrameSnapshot> previous;
    {
        QMutexLocker locker(&m_mutex);
        if (m_notificationPending) {
            previous = m_latest;
        }
    }
    // Carry fullRefresh forward when coalescing over an unacknowledged snapshot.
    if (previous && previous->fullRefresh) {
        snapshot.fullRefresh = true;
    }
    const auto latest =
        std::make_shared<const TerminalFrameSnapshot>(std::move(snapshot));
    QMutexLocker locker(&m_mutex);
    m_latest = latest;
    if (m_notificationPending) {
        return false;
    }
    m_notificationPending = true;
    m_notifiedSequence = m_latest->sequence;
    return true;
}

TerminalFrameSnapshot TerminalFrameStore::latest() const {
    const std::shared_ptr<const TerminalFrameSnapshot> snapshot = latestShared();
    return snapshot ? *snapshot : TerminalFrameSnapshot{};
}

std::shared_ptr<const TerminalFrameSnapshot> TerminalFrameStore::latestShared() const {
    QMutexLocker locker(&m_mutex);
    return m_latest;
}

void TerminalFrameStore::setDirectConsumer(DirectConsumer consumer)
{
    QMutexLocker locker(&m_consumerMutex);
    m_directConsumer = std::move(consumer);
}

bool TerminalFrameStore::deliverDirect() const
{
    QMutexLocker consumerLocker(&m_consumerMutex);
    if (!m_directConsumer) {
        return false;
    }
    std::shared_ptr<const TerminalFrameSnapshot> snapshot;
    {
        QMutexLocker locker(&m_mutex);
        snapshot = m_latest;
    }
    if (!snapshot || snapshot->sequence == 0) {
        return false;
    }
    m_directConsumer(std::move(snapshot));
    return true;
}

FrameNotificationDisposition TerminalFrameStore::acknowledgeNotification(
    quint64 consumedSequence) {
    QMutexLocker locker(&m_mutex);
    if (!m_notificationPending || consumedSequence == 0) {
        return FrameNotificationDisposition::Rejected;
    }
    // GUI may ACK either the notified sequence or a newer coalesced latest().
    if (consumedSequence < m_notifiedSequence || consumedSequence > m_latest->sequence) {
        return FrameNotificationDisposition::Rejected;
    }
    if (consumedSequence < m_latest->sequence) {
        m_notifiedSequence = m_latest->sequence;
        return FrameNotificationDisposition::NotifyAgain;
    }
    m_notificationPending = false;
    m_notifiedSequence = 0;
    return FrameNotificationDisposition::Released;
}

void TerminalFrameStore::discardNotification() {
    QMutexLocker locker(&m_mutex);
    m_notificationPending = false;
    m_notifiedSequence = 0;
}

bool TerminalFrameStore::notificationPending() const {
    QMutexLocker locker(&m_mutex);
    return m_notificationPending;
}

void TerminalFrameStore::setSelectedText(QString text)
{
    QMutexLocker locker(&m_mutex);
    m_selectedText = std::move(text);
}

QString TerminalFrameStore::selectedText() const
{
    QMutexLocker locker(&m_mutex);
    return m_selectedText;
}

} // namespace span::terminal
