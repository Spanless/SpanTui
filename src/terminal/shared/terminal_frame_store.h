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

    bool publish(TerminalFrameSnapshot snapshot);
    TerminalFrameSnapshot latest() const;
    std::shared_ptr<const TerminalFrameSnapshot> latestShared() const;
    void setDirectConsumer(DirectConsumer consumer);
    bool deliverDirect() const;
    FrameNotificationDisposition acknowledgeNotification(quint64 consumedSequence);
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
    quint64 m_notifiedSequence = 0;
};

} // namespace span::terminal
