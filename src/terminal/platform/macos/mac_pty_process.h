#pragma once

#include "terminal/api/terminal_process.h"

#include <memory>

namespace span::terminal {

class MacPtyProcess final : public TerminalProcess {
public:
    MacPtyProcess();
    ~MacPtyProcess() override;

    MacPtyProcess(const MacPtyProcess &) = delete;
    MacPtyProcess &operator=(const MacPtyProcess &) = delete;

    static QString defaultShellCommand();

    bool start(const StartOptions &options, OutputCallback outputCallback, ExitCallback exitCallback = {},
               QString *errorMessage = nullptr) override;
    bool write(const QByteArray &bytes, TerminalInputKind kind = TerminalInputKind::User) override;
    bool cancelPendingWritesAndInterrupt() override;
    void requestResize(int columns, int rows) override;
    bool prefersNonBlockingOutput() const override;
    void setReadPaused(bool paused) override;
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
