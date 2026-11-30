#pragma once

#include <QByteArray>
#include <QMetaType>
#include <QString>
#include <QVector>
#include <QtGlobal>

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>

namespace span::terminal {

enum class TerminalInputKind : quint8 { User, Protocol, PasteBegin, PasteEnd };

struct TerminalPasteOffer {
    QVector<std::pair<QByteArray, QByteArray>> representations;
    QString declinedMessage;
};

// Transport and user epochs are independent: interrupt revokes user writes, not protocol replies.
struct TerminalInputEpoch {
    std::mutex outputMutex;
    std::atomic_bool active{true};
    std::atomic<quint64> userSerial{1};
};

struct TerminalInputToken {
    std::shared_ptr<TerminalInputEpoch> epoch;
    quint64 userSerial = 0;
    TerminalInputKind kind = TerminalInputKind::Protocol;

    bool valid() const {
        return epoch && epoch->active.load(std::memory_order_acquire)
            && (kind == TerminalInputKind::Protocol
                || userSerial == epoch->userSerial.load(std::memory_order_acquire));
    }
};

} // namespace span::terminal

Q_DECLARE_METATYPE(span::terminal::TerminalInputToken)
