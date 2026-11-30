#pragma once

#include "terminal/api/terminal_process.h"

#include <QByteArray>
#include <QColor>
#include <QList>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

namespace span::terminal {

class WinConPtyProcess final : public TerminalProcess {
public:
    using StartOptions = TerminalProcess::StartOptions;
    using OutputCallback = TerminalProcess::OutputCallback;
    using ExitCallback = TerminalProcess::ExitCallback;

    WinConPtyProcess();
    ~WinConPtyProcess() override;

    WinConPtyProcess(const WinConPtyProcess &) = delete;
    WinConPtyProcess &operator=(const WinConPtyProcess &) = delete;

    static QString defaultShellCommand();
    static bool usesBundledConPty();
    static void setPreferSystemConPty(bool prefer);

    bool start(const StartOptions &options,
               OutputCallback outputCallback,
               ExitCallback exitCallback = {},
               QString *errorMessage = nullptr) override;
    bool write(const QByteArray &bytes, TerminalInputKind kind = TerminalInputKind::User) override;
    bool cancelPendingWritesAndInterrupt() override;
    void requestResize(int columns, int rows) override;
    void clearScreen() override;
    void stop() override;
    bool isRunning() const override;
    qsizetype pendingWriteBytes() const override;
    quint32 processId() const override;
    QList<quint32> jobProcessIds() const override;

private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace span::terminal
