#pragma once

#include "terminal/api/terminal_types.h"

#include <QMutex>
#include <QString>
#include <functional>
#include <memory>

namespace span::terminal {
enum class FrameNotificationDisposition : quint8 {
    Rejected,
    Released,
    NotifyAgain,
};

class TerminalFrameStore final {
public:
    using DirectConsumer = std::function<void(std::shared_ptr<const TerminalFrameSnapshot>)>;

    // True when the GUI needs a notification; false when one is outstanding
    // (latest() still holds the newer frame).
    bool publish(TerminalFrameSnapshot snapshot);
    TerminalFrameSnapshot latest() const;
    std::shared_ptr<const TerminalFrameSnapshot> latestShared() const;
    // Registers (or clears when empty) a direct delivery sink. Serialized with
    // deliverDirect() via m_consumerMutex so clearing waits for any in-flight
    // delivery before the sink target is torn down.
    void setDirectConsumer(DirectConsumer consumer);
    // Delivers the latest snapshot directly to the registered consumer without
    // holding m_mutex during invocation. Returns false when no direct consumer
    // is registered (or no frame is available) so callers fall back to queued
    // notification.
    bool deliverDirect() const;
    // When a snapshot newer than the copied one exists, the reservation is
    // re-armed atomically: exactly one follow-up notification.
    FrameNotificationDisposition acknowledgeNotification(quint64 consumedSequence);
    // Used by the producer thread when a render consumer detaches. Serialized
    // with publish() so a hide/show boundary cannot retain a stale reservation.
    void discardNotification();
    bool notificationPending() const;
    void setSelectedText(QString text);
    QString selectedText() const;

private:
    mutable QMutex m_mutex;
    mutable QMutex m_consumerMutex;
    std::shared_ptr<const TerminalFrameSnapshot> m_latest =
        std::make_shared<const TerminalFrameSnapshot>();
    DirectConsumer m_directConsumer;
    QString m_selectedText;
    bool m_notificationPending = false;
    // Sequence that opened the current notification. Coalesced publishes may
    // advance m_latest.sequence while this stays put until the GUI ACKs.
    quint64 m_notifiedSequence = 0;
};

} // namespace span::terminal
