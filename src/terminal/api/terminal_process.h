#pragma once

#include "terminal/api/terminal_input_transaction.h"
#include "terminal/terminal_constants.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>

#include <functional>

namespace span::terminal {

// Thread-safe: start()/stop() block; other calls return immediately; callbacks run on backend threads.
class TerminalProcess {
public:
    struct StartOptions {
        QString commandLine;
        QString workingDirectory;
        int columns = kDefaultColumns;
        int rows = kDefaultRows;
        QString colorFgBg;
        QHash<QString, QString> environment;
    };

    using OutputCallback = std::function<void(const QByteArray &bytes, bool endsWrite)>;
    using ExitCallback = std::function<void(quint32)>;

    virtual ~TerminalProcess() = default;
    virtual bool start(const StartOptions &options,
                       OutputCallback outputCallback,
                       ExitCallback exitCallback,
                       QString *errorMessage) = 0;
    virtual bool write(const QByteArray &bytes,
                       TerminalInputKind kind = TerminalInputKind::User) = 0;
    virtual bool cancelPendingWritesAndInterrupt() = 0;
    virtual void requestResize(int columns, int rows) = 0;
    virtual void clearScreen() {}
    virtual bool prefersNonBlockingOutput() const { return false; }
    virtual void setReadPaused(bool) {}
    virtual void stop() = 0;
    virtual bool isRunning() const = 0;
    virtual qsizetype pendingWriteBytes() const = 0;
    virtual quint32 processId() const = 0;
    virtual QList<quint32> jobProcessIds() const = 0;
};

} // namespace span::terminal
