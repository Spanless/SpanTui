#include "terminal/platform/macos/mac_pty_process.h"

#include "core/core_constants.h"
#include "terminal/api/platform_terminal.h"
#include "terminal/api/shell_catalog.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include <fcntl.h>
#include <sys/event.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <langinfo.h>
#include <util.h>
#include <xlocale.h>

namespace span::terminal {

namespace {

constexpr qsizetype kMaximumPendingWriteBytes = 1024 * 1024;
constexpr qsizetype kReadChunkBytes = 64 * 1024;
constexpr qsizetype kMaxReadBytesPerTurn = 128 * 1024;
constexpr auto kHangupGrace = std::chrono::milliseconds(250);
constexpr auto kWorkerThreadReapPollInterval = std::chrono::milliseconds(5);
constexpr uintptr_t kWakeEventIdent = 1;
constexpr int kMaxEventsPerWait = 64;
// macOS ships xterm-256color terminfo, not xterm-kitty.
constexpr QLatin1StringView kTerm{"xterm-256color"};
constexpr QLatin1StringView kForeignTerminalVariables[]{
    QLatin1StringView{"TERM_SESSION_ID"},
    QLatin1StringView{"ITERM_SESSION_ID"},
    QLatin1StringView{"LC_TERMINAL"},
    QLatin1StringView{"LC_TERMINAL_VERSION"},
};

QString loginShell()
{
    const QString shell = qEnvironmentVariable("SHELL");
    return !shell.isEmpty() && QFileInfo(shell).isExecutable() ? shell : QStringLiteral("/bin/zsh");
}

QString systemErrorMessage(const QString &prefix, int error)
{
    return prefix + QLatin1Char(' ') + QString::fromLocal8Bit(std::strerror(error));
}

bool isUtf8Locale(const QString &name)
{
    if (name.isEmpty()) {
        return false;
    }
    const locale_t locale = newlocale(LC_CTYPE_MASK, name.toLocal8Bit().constData(), nullptr);
    if (!locale) {
        return false;
    }
    const bool utf8 = qstrcmp(nl_langinfo_l(CODESET, locale), "UTF-8") == 0;
    freelocale(locale);
    return utf8;
}

QString fallbackUtf8Locale()
{
    const QString system = QLocale::system().name() + QStringLiteral(".UTF-8");
    return isUtf8Locale(system) ? system : QStringLiteral("en_US.UTF-8");
}

// Unset/invalid locale (Finder launch or zh_US.UTF-8) drops shells to C locale,
// breaking non-ASCII display and backspace.
void ensureUtf8Locale(QProcessEnvironment &environment)
{
    const QString fallback = fallbackUtf8Locale();
    for (const QString &name : {QStringLiteral("LC_ALL"), QStringLiteral("LC_CTYPE")}) {
        const QString value = environment.value(name);
        if (!value.isEmpty() && !isUtf8Locale(value)) {
            environment.insert(name, fallback);
        }
    }
    if (!isUtf8Locale(environment.value(QStringLiteral("LANG")))) {
        environment.insert(QStringLiteral("LANG"), fallback);
    }
}

std::vector<QByteArray> terminalEnvironment(const QString &colorFgBg, const QHash<QString, QString> &overrides)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const QLatin1StringView name : kForeignTerminalVariables) {
        environment.remove(QString(name));
    }
    environment.insert(QStringLiteral("TERM"), QString(kTerm));
    environment.insert(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
    environment.insert(QStringLiteral("TERM_PROGRAM"), QString(core::kProductName));
    environment.insert(QStringLiteral("TERM_PROGRAM_VERSION"), QStringLiteral(SPANTUI_VERSION));
    environment.insert(QStringLiteral("COLORFGBG"), colorFgBg.isEmpty() ? QStringLiteral("15;0") : colorFgBg);
    ensureUtf8Locale(environment);
    for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) {
        environment.insert(it.key(), it.value());
    }
    std::vector<QByteArray> entries;
    for (const QString &entry : environment.toStringList()) {
        entries.push_back(entry.toUtf8());
    }
    return entries;
}

std::vector<char *> pointers(std::vector<QByteArray> &values)
{
    std::vector<char *> result;
    result.reserve(values.size() + 1);
    for (QByteArray &value : values) {
        result.push_back(value.data());
    }
    result.push_back(nullptr);
    return result;
}

quint32 exitCodeOf(int status)
{
    if (WIFEXITED(status)) return quint32(WEXITSTATUS(status));
    if (WIFSIGNALED(status)) return quint32(128 + WTERMSIG(status));
    return 0;
}

// Post-fork child: async-signal-safe calls only (other parent threads may hold locks).
[[noreturn]] void execChild(const char *program, char *const argv[], char *const envp[], const char *directory,
                            int errorPipe)
{
    // Ignored signals and blocked mask survive exec.
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    struct sigaction defaultAction{};
    defaultAction.sa_handler = SIG_DFL;
    for (int signal = 1; signal < NSIG; ++signal) {
        sigaction(signal, &defaultAction, nullptr);
    }
    // Enable IUTF8 so line editing erases UTF-8 characters, not bytes.
    struct termios attributes{};
    if (tcgetattr(STDIN_FILENO, &attributes) == 0) {
        attributes.c_iflag |= IUTF8;
        tcsetattr(STDIN_FILENO, TCSANOW, &attributes);
    }
    if (chdir(directory) == 0) {
        execve(program, argv, envp);
    }
    const int error = errno;
    (void)!::write(errorPipe, &error, sizeof error);
    _exit(127);
}

void setDescriptorFlags(int fd, bool nonBlocking)
{
    fcntl(fd, F_SETFD, fcntl(fd, F_GETFD) | FD_CLOEXEC);
    if (nonBlocking) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

std::atomic<uintptr_t> g_nextSessionId{1};
thread_local bool g_onMultiplexerThread = false;

struct PtySession {
    struct PendingWrite {
        QByteArray bytes;
        TerminalInputKind kind;
    };

    struct CallbackGuard {
        PtySession *session;
        ~CallbackGuard()
        {
            {
                const std::lock_guard<std::mutex> lock(session->mutex);
                --session->activeCallbacks;
            }
            session->callbacksChanged.notify_all();
        }
    };

    const uintptr_t sessionId = g_nextSessionId.fetch_add(1, std::memory_order_relaxed);
    int master = -1;
    pid_t pid = 0;
    MacPtyProcess::OutputCallback outputCallback;
    MacPtyProcess::ExitCallback exitCallback;
    std::atomic_bool running = false;
    bool readOpen = true;
    bool readPaused = false;

    // Lock order: reapMutex -> mutex -> masterMutex -> multiplexer::mutex.
    std::mutex reapMutex;
    bool reaped = false;

    std::mutex mutex;
    std::condition_variable exitedChanged;
    std::condition_variable callbacksChanged;
    int activeCallbacks = 0;
    bool stopping = false;
    bool exited = false;
    bool exitHandled = false;
    int exitStatus = 0;
    bool writesClosed = false;
    std::deque<PendingWrite> pendingWrites;
    QByteArray writeInFlight;
    qsizetype writeOffset = 0;
    bool bracketedPasteInFlight = false;
    qsizetype pendingWriteBytes = 0;

    std::mutex masterMutex;

    ~PtySession()
    {
        if (master >= 0) ::close(master);
    }

    bool tryReapNonBlocking()
    {
        bool newlyReaped = false;
        {
            const std::lock_guard<std::mutex> reapLock(reapMutex);
            if (reaped) return true;
            int status = 0;
            pid_t result = 0;
            do {
                result = waitpid(pid, &status, WNOHANG);
            } while (result < 0 && errno == EINTR);
            if (result == 0) return false;
            reaped = true;
            newlyReaped = true;
            const std::lock_guard<std::mutex> lock(mutex);
            exited = true;
            exitStatus = result == pid ? status : 0;
            writesClosed = true;
        }
        if (newlyReaped) exitedChanged.notify_all();
        return true;
    }

    void reapBlocking()
    {
        bool newlyReaped = false;
        {
            const std::lock_guard<std::mutex> reapLock(reapMutex);
            if (reaped) return;
            int status = 0;
            pid_t result = 0;
            do {
                result = waitpid(pid, &status, 0);
            } while (result < 0 && errno == EINTR);
            reaped = true;
            newlyReaped = true;
            const std::lock_guard<std::mutex> lock(mutex);
            exited = true;
            exitStatus = result == pid ? status : 0;
            writesClosed = true;
        }
        if (newlyReaped) exitedChanged.notify_all();
    }

    bool isReadOpen()
    {
        const std::lock_guard<std::mutex> lock(masterMutex);
        return readOpen;
    }

    bool isReadPaused()
    {
        const std::lock_guard<std::mutex> lock(masterMutex);
        return readPaused;
    }

    void markReadClosed()
    {
        const std::lock_guard<std::mutex> lock(masterMutex);
        readOpen = false;
    }

    // mutex held; arms EVFILT_WRITE only on EAGAIN.
    void pumpWrites();

    bool readOutput(std::vector<char> &buffer, bool *more, qsizetype *bytesRead = nullptr)
    {
        if (bytesRead) *bytesRead = 0;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            if (stopping) {
                *more = false;
                return false;
            }
        }

        qsizetype filled = 0;
        bool open = true;
        bool dry = false;
        {
            const std::lock_guard<std::mutex> lock(masterMutex);
            if (master < 0) {
                *more = false;
                return false;
            }
            while (filled < kReadChunkBytes) {
                const ssize_t count = ::read(master, buffer.data() + filled, size_t(kReadChunkBytes - filled));
                if (count > 0) {
                    filled += count;
                } else if (count < 0 && errno == EINTR) {
                    continue;
                } else {
                    open = count < 0 && errno == EAGAIN;
                    dry = true;
                    break;
                }
            }
            if (!dry) {
                int available = 0;
                dry = ioctl(master, FIONREAD, &available) != 0 || available == 0;
            }
        }

        if (bytesRead) *bytesRead = filled;
        if (filled > 0) {
            MacPtyProcess::OutputCallback callback;
            {
                const std::lock_guard<std::mutex> lock(mutex);
                if (stopping) {
                    *more = false;
                    return false;
                }
                if (outputCallback) {
                    callback = outputCallback;
                    ++activeCallbacks;
                }
            }
            if (callback) {
                CallbackGuard guard{this};
                callback(QByteArray(buffer.data(), int(filled)), dry);
            }
        }

        *more = open && !dry;
        return open;
    }

    void endAfterIoFailure()
    {
        const pid_t foreground = pid > 0 ? foregroundGroup() : -1;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            writesClosed = true;
            pendingWrites.clear();
            writeInFlight.clear();
            writeOffset = 0;
            pendingWriteBytes = 0;
            if (stopping || exitHandled) return;
        }
        if (pid > 0 && !tryReapNonBlocking()) {
            hangUp(foreground);
            const auto deadline = std::chrono::steady_clock::now() + kHangupGrace;
            while (!tryReapNonBlocking() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(kWorkerThreadReapPollInterval);
            }
            if (!tryReapNonBlocking()) {
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
                if (foreground > 0 && foreground != pid) kill(-foreground, SIGKILL);
            }
        }
        if (pid > 0) reapBlocking();

        int status = 0;
        MacPtyProcess::ExitCallback callback;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            if (stopping || exitHandled) return;
            exitHandled = true;
            status = exitStatus;
            if (exitCallback) {
                callback = exitCallback;
                ++activeCallbacks;
            }
        }
        running = false;
        if (callback) {
            CallbackGuard guard{this};
            callback(exitCodeOf(status));
        }
    }

    pid_t foregroundGroup()
    {
        const std::lock_guard<std::mutex> lock(masterMutex);
        return master >= 0 ? tcgetpgrp(master) : -1;
    }

    // SIGHUP both the shell session and foreground job's process group.
    void hangUp(pid_t foreground)
    {
        kill(-pid, SIGHUP);
        kill(pid, SIGHUP);
        if (foreground > 0 && foreground != pid) kill(-foreground, SIGHUP);
    }

    void shutdown();
};

// Shared kqueue multiplexer thread; starts on 0->1 sessions and exits on 1->0.
class MacPtyMultiplexer final {
public:
    bool ensureOpen(int *errorOut)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        return ensureOpenLocked(errorOut);
    }

    bool registerSession(const std::shared_ptr<PtySession> &session, int *errorOut)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!ensureOpenLocked(errorOut)) return false;

        const int fd = kq.load(std::memory_order_acquire);
        struct kevent readEvent{};
        EV_SET(&readEvent, uintptr_t(session->master), EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0,
               reinterpret_cast<void *>(session->sessionId));
        while (kevent(fd, &readEvent, 1, nullptr, 0, nullptr) < 0) {
            if (errno == EINTR) continue;
            if (errorOut) *errorOut = errno;
            return false;
        }

        struct kevent procEvent{};
        EV_SET(&procEvent, uintptr_t(session->pid), EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0,
               reinterpret_cast<void *>(session->sessionId));
        while (kevent(fd, &procEvent, 1, nullptr, 0, nullptr) < 0) {
            if (errno == EINTR) continue;
            // ESRCH means child is already a zombie; tryReapNonBlocking() right after handles it.
            if (errno == ESRCH) break;
            const int savedError = errno;
            deleteFilter(uintptr_t(session->master), EVFILT_READ);
            if (errorOut) *errorOut = savedError;
            return false;
        }

        byMaster[session->master] = session;
        byPid[session->pid] = session;
        if (!workerRunning) {
            if (worker.joinable()) worker.join();
            workerRunning = true;
            worker = std::thread([this]() { run(); });
        }
        return true;
    }

    void armWrite(int masterFd, uintptr_t sessionId) const
    {
        const int fd = kq.load(std::memory_order_acquire);
        if (fd < 0 || masterFd < 0) return;
        struct kevent writeEvent{};
        EV_SET(&writeEvent, uintptr_t(masterFd), EVFILT_WRITE, EV_ADD | EV_ENABLE | EV_ONESHOT, 0, 0,
               reinterpret_cast<void *>(sessionId));
        while (kevent(fd, &writeEvent, 1, nullptr, 0, nullptr) < 0 && errno == EINTR) {}
    }

    void notifyExited(const std::shared_ptr<PtySession> &session)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        const auto it = byPid.find(session->pid);
        if (it == byPid.end() || it->second.get() != session.get()) return;
        pendingExits.push_back(session);
        wakeLocked();
    }

    void setMasterReadEnabled(PtySession *session, bool enabled) const
    {
        const std::lock_guard<std::mutex> masterLock(session->masterMutex);
        const bool paused = !enabled;
        if (session->readPaused == paused) return;
        session->readPaused = paused;
        const int masterFd = session->master;
        if (masterFd < 0 || !session->readOpen) return;
        const int fd = kq.load(std::memory_order_acquire);
        if (fd < 0) return;
        struct kevent ev{};
        EV_SET(&ev, uintptr_t(masterFd), EVFILT_READ, enabled ? EV_ENABLE : EV_DISABLE, 0, 0,
               reinterpret_cast<void *>(session->sessionId));
        while (kevent(fd, &ev, 1, nullptr, 0, nullptr) < 0 && errno == EINTR) {}
    }

    void deleteMasterRead(PtySession *session) const
    {
        const std::lock_guard<std::mutex> masterLock(session->masterMutex);
        session->readOpen = false;
        const int masterFd = session->master;
        if (masterFd < 0) return;
        deleteFilter(uintptr_t(masterFd), EVFILT_READ);
    }

    void unregisterMaster(PtySession *session)
    {
        const std::lock_guard<std::mutex> masterLock(session->masterMutex);
        session->readOpen = false;
        const int masterFd = session->master;
        if (masterFd < 0) return;
        const std::lock_guard<std::mutex> lock(mutex);
        const auto it = byMaster.find(masterFd);
        if (it != byMaster.end() && it->second.get() == session) {
            byMaster.erase(it);
            deleteMasterFilters(masterFd);
            wakeIfIdleLocked();
        }
    }

    void unregisterPid(PtySession *session)
    {
        if (session->pid <= 0) return;
        const std::lock_guard<std::mutex> lock(mutex);
        const auto it = byPid.find(session->pid);
        if (it != byPid.end() && it->second.get() == session) {
            byPid.erase(it);
            deleteFilter(uintptr_t(session->pid), EVFILT_PROC);
            wakeIfIdleLocked();
        }
    }

    void unregisterSession(PtySession *session)
    {
        unregisterMaster(session);
        unregisterPid(session);
    }

    static bool isOnWorkerThread() { return g_onMultiplexerThread; }

private:
    bool ensureOpenLocked(int *errorOut)
    {
        if (kq.load(std::memory_order_acquire) >= 0) return true;
        const int fd = kqueue();
        if (fd < 0) {
            if (errorOut) *errorOut = errno;
            return false;
        }
        setDescriptorFlags(fd, false);
        struct kevent wakeEvent{};
        EV_SET(&wakeEvent, kWakeEventIdent, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
        while (kevent(fd, &wakeEvent, 1, nullptr, 0, nullptr) < 0) {
            if (errno == EINTR) continue;
            const int savedError = errno;
            ::close(fd);
            if (errorOut) *errorOut = savedError;
            return false;
        }
        kq.store(fd, std::memory_order_release);
        return true;
    }

    void deleteFilter(uintptr_t ident, int16_t filter) const
    {
        const int fd = kq.load(std::memory_order_acquire);
        if (fd < 0) return;
        struct kevent ev{};
        EV_SET(&ev, ident, filter, EV_DELETE, 0, 0, nullptr);
        while (kevent(fd, &ev, 1, nullptr, 0, nullptr) < 0 && errno == EINTR) {}
    }

    void deleteMasterFilters(int masterFd) const
    {
        deleteFilter(uintptr_t(masterFd), EVFILT_READ);
        deleteFilter(uintptr_t(masterFd), EVFILT_WRITE);
    }

    void wakeLocked() const
    {
        const int fd = kq.load(std::memory_order_acquire);
        if (fd < 0) return;
        struct kevent ev{};
        EV_SET(&ev, kWakeEventIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
        while (kevent(fd, &ev, 1, nullptr, 0, nullptr) < 0 && errno == EINTR) {}
    }

    void wakeIfIdleLocked() const
    {
        if (workerRunning && byMaster.empty() && byPid.empty() && pendingExits.empty()) {
            wakeLocked();
        }
    }

    std::shared_ptr<PtySession> findByMaster(int masterFd, uintptr_t sessionId)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        const auto it = byMaster.find(masterFd);
        if (it == byMaster.end() || it->second->sessionId != sessionId) return {};
        return it->second;
    }

    std::shared_ptr<PtySession> findByPid(pid_t pid, uintptr_t sessionId)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        const auto it = byPid.find(pid);
        if (it == byPid.end() || it->second->sessionId != sessionId) return {};
        return it->second;
    }

    void removePidEntry(PtySession *session)
    {
        if (session->pid <= 0) return;
        const std::lock_guard<std::mutex> lock(mutex);
        const auto it = byPid.find(session->pid);
        if (it != byPid.end() && it->second.get() == session) {
            byPid.erase(it);
            wakeIfIdleLocked();
        }
    }

    void handleReadable(const std::shared_ptr<PtySession> &session, std::vector<char> &buffer, uint16_t flags)
    {
        bool open = session->isReadOpen();
        if (!open) return;
        bool paused = session->isReadPaused();
        bool more = !paused;
        qsizetype totalRead = 0;
        while (open && more && !paused && totalRead < kMaxReadBytesPerTurn) {
            qsizetype chunkRead = 0;
            open = session->readOutput(buffer, &more, &chunkRead);
            totalRead += chunkRead;
            paused = session->isReadPaused();
        }
        // Only close on EV_EOF once drained; capped or paused reads may still hold buffered output.
        if (open && (flags & EV_EOF) && !more && !paused) {
            open = false;
        }
        if (!open) {
            deleteMasterRead(session.get());
            const std::lock_guard<std::mutex> lock(session->mutex);
            session->writesClosed = true;
            session->pendingWrites.clear();
            session->writeInFlight.clear();
            session->writeOffset = 0;
            session->pendingWriteBytes = 0;
        }
    }

    void handleWritable(const std::shared_ptr<PtySession> &session)
    {
        const std::lock_guard<std::mutex> lock(session->mutex);
        if (session->stopping) return;
        session->pumpWrites();
    }

    void handleChildExit(const std::shared_ptr<PtySession> &session, std::vector<char> &buffer)
    {
        int status = 0;
        {
            const std::lock_guard<std::mutex> lock(session->mutex);
            if (session->stopping || session->exitHandled) return;
            session->exitHandled = true;
            status = session->exitStatus;
        }

        bool open = session->isReadOpen();
        bool paused = session->isReadPaused();
        bool more = open && !paused;
        qsizetype totalRead = 0;
        while (open && more && !paused && totalRead < kMaxReadBytesPerTurn) {
            qsizetype chunkRead = 0;
            open = session->readOutput(buffer, &more, &chunkRead);
            totalRead += chunkRead;
            if (!open) {
                session->markReadClosed();
            } else {
                paused = session->isReadPaused();
            }
        }

        unregisterSession(session.get());
        session->running = false;

        MacPtyProcess::ExitCallback callback;
        {
            const std::lock_guard<std::mutex> lock(session->mutex);
            if (!session->stopping && session->exitCallback) {
                callback = session->exitCallback;
                ++session->activeCallbacks;
            }
        }
        if (callback) {
            PtySession::CallbackGuard guard{session.get()};
            callback(exitCodeOf(status));
        }
    }

    bool failAllSessions()
    {
        std::vector<std::shared_ptr<PtySession>> sessions;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            auto addUnique = [&sessions](const std::shared_ptr<PtySession> &session) {
                if (std::find(sessions.begin(), sessions.end(), session) == sessions.end()) {
                    sessions.push_back(session);
                }
            };
            for (const auto &entry : byMaster) {
                deleteMasterFilters(entry.first);
                addUnique(entry.second);
            }
            for (const auto &entry : byPid) {
                deleteFilter(uintptr_t(entry.first), EVFILT_PROC);
                addUnique(entry.second);
            }
            for (const auto &session : pendingExits) {
                addUnique(session);
            }
            byMaster.clear();
            byPid.clear();
            pendingExits.clear();
        }
        for (const auto &session : sessions) {
            session->endAfterIoFailure();
        }
        const std::lock_guard<std::mutex> lock(mutex);
        if (!byMaster.empty() || !byPid.empty() || !pendingExits.empty()) return true;
        workerRunning = false;
        return false;
    }

    void run()
    {
        struct WorkerThreadFlagGuard {
            WorkerThreadFlagGuard() { g_onMultiplexerThread = true; }
            ~WorkerThreadFlagGuard() { g_onMultiplexerThread = false; }
        } threadGuard;

        std::vector<char> buffer(static_cast<size_t>(kReadChunkBytes));
        struct kevent events[kMaxEventsPerWait];
        const int fd = kq.load(std::memory_order_acquire);

        for (;;) {
            std::vector<std::shared_ptr<PtySession>> exitsToHandle;
            {
                const std::lock_guard<std::mutex> lock(mutex);
                exitsToHandle.swap(pendingExits);
                if (exitsToHandle.empty() && byMaster.empty() && byPid.empty()) {
                    workerRunning = false;
                    return;
                }
            }

            for (const auto &session : exitsToHandle) {
                handleChildExit(session, buffer);
            }

            {
                const std::lock_guard<std::mutex> lock(mutex);
                if (!pendingExits.empty()) continue;
                if (byMaster.empty() && byPid.empty()) {
                    workerRunning = false;
                    return;
                }
            }

            const int ready = kevent(fd, nullptr, 0, events, kMaxEventsPerWait, nullptr);
            if (ready < 0) {
                if (errno == EINTR) continue;
                qWarning("Terminal I/O wait failed: %s", std::strerror(errno));
                if (failAllSessions()) continue;
                return;
            }

            for (int i = 0; i < ready; ++i) {
                const struct kevent &ev = events[i];
                if (ev.filter == EVFILT_USER) continue;

                const auto eventSessionId = reinterpret_cast<uintptr_t>(ev.udata);
                if (ev.filter == EVFILT_READ) {
                    const auto session = findByMaster(int(ev.ident), eventSessionId);
                    if (!session) continue;
                    handleReadable(session, buffer, ev.flags);
                } else if (ev.filter == EVFILT_WRITE) {
                    const auto session = findByMaster(int(ev.ident), eventSessionId);
                    if (!session) continue;
                    handleWritable(session);
                } else if (ev.filter == EVFILT_PROC) {
                    const auto session = findByPid(pid_t(ev.ident), eventSessionId);
                    if (!session) continue;
                    if ((ev.flags & EV_ERROR) && int(ev.data) != ESRCH) continue;
                    session->reapBlocking();
                    removePidEntry(session.get());
                    handleChildExit(session, buffer);
                }
            }
        }
    }

    std::atomic<int> kq{-1};
    std::mutex mutex;
    std::unordered_map<int, std::shared_ptr<PtySession>> byMaster;
    std::unordered_map<pid_t, std::shared_ptr<PtySession>> byPid;
    std::vector<std::shared_ptr<PtySession>> pendingExits;
    std::thread worker;
    bool workerRunning = false;
};

// Intentionally leaked: detached retireProcess threads may call stop() during exit.
static MacPtyMultiplexer *multiplexer()
{
    static auto *instance = new MacPtyMultiplexer;
    return instance;
}

void PtySession::pumpWrites()
{
    const std::lock_guard<std::mutex> masterLock(masterMutex);
    if (master < 0) writesClosed = true;
    while (!writesClosed) {
        if (writeOffset >= writeInFlight.size()) {
            writeInFlight.clear();
            writeOffset = 0;
            if (pendingWrites.empty()) return;
            PendingWrite next = std::move(pendingWrites.front());
            pendingWrites.pop_front();
            if (next.kind == TerminalInputKind::PasteBegin) bracketedPasteInFlight = true;
            if (next.kind == TerminalInputKind::PasteEnd) bracketedPasteInFlight = false;
            pendingWriteBytes -= next.bytes.size();
            writeInFlight = std::move(next.bytes);
        }
        const ssize_t written =
            ::write(master, writeInFlight.constData() + writeOffset, size_t(writeInFlight.size() - writeOffset));
        if (written > 0) {
            writeOffset += written;
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else if (written < 0 && errno == EAGAIN) {
            if (!stopping) multiplexer()->armWrite(master, sessionId);
            return;
        } else {
            writesClosed = true;
        }
    }
    writeInFlight.clear();
    writeOffset = 0;
    pendingWrites.clear();
    pendingWriteBytes = 0;
}

void PtySession::shutdown()
{
    {
        const std::lock_guard<std::mutex> lock(mutex);
        stopping = true;
        writesClosed = true;
        pendingWrites.clear();
        pendingWriteBytes = 0;
        writeInFlight.clear();
        writeOffset = 0;
    }
    exitedChanged.notify_all();

    auto *mux = multiplexer();
    mux->unregisterMaster(this);
    const bool onWorkerThread = MacPtyMultiplexer::isOnWorkerThread();
    if (!onWorkerThread) {
        std::unique_lock<std::mutex> lock(mutex);
        callbacksChanged.wait(lock, [this]() { return activeCallbacks == 0; });
    }

    bool alreadyReaped = false;
    {
        const std::lock_guard<std::mutex> lock(mutex);
        alreadyReaped = exited;
    }
    const pid_t foreground = pid > 0 ? foregroundGroup() : -1;
    if (!alreadyReaped && pid > 0) hangUp(foreground);
    {
        const std::lock_guard<std::mutex> lock(masterMutex);
        if (master >= 0) ::close(master);
        master = -1;
    }
    if (!alreadyReaped && pid > 0) {
        if (onWorkerThread) {
            const auto deadline = std::chrono::steady_clock::now() + kHangupGrace;
            while (!tryReapNonBlocking() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(kWorkerThreadReapPollInterval);
            }
            bool childExited = false;
            {
                const std::lock_guard<std::mutex> lock(mutex);
                childExited = exited;
            }
            if (!childExited) {
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
            }
        } else {
            std::unique_lock<std::mutex> lock(mutex);
            if (!exitedChanged.wait_for(lock, kHangupGrace, [this]() { return exited; })) {
                lock.unlock();
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
            }
        }
    }
    // Kill foreground job that ignored SIGHUP (matches Windows job object teardown).
    if (foreground > 0 && foreground != pid) kill(-foreground, SIGKILL);
    mux->unregisterPid(this);
    if (pid > 0) reapBlocking();
    running = false;
}

} // namespace

struct MacPtyProcess::Impl final : PtySession {};

MacPtyProcess::MacPtyProcess() = default;

MacPtyProcess::~MacPtyProcess()
{
    stop();
}

QString MacPtyProcess::defaultShellCommand()
{
    return shellCommandLine(loginShell(), QStringLiteral("-l"));
}

bool MacPtyProcess::start(const StartOptions &options, OutputCallback outputCallback, ExitCallback exitCallback,
                          QString *errorMessage)
{
    stop();
    const auto fail = [errorMessage](const QString &message) {
        if (errorMessage) *errorMessage = message;
        return false;
    };

    QString commandLine = options.commandLine.trimmed();
    if (commandLine.isEmpty()) commandLine = defaultShellCommand();
    const QStringList arguments = QProcess::splitCommand(commandLine);
    if (arguments.isEmpty()) return fail(QStringLiteral("Could not start shell: empty command line."));
    QString program = arguments.first();
    if (!program.contains(QLatin1Char('/'))) program = QStandardPaths::findExecutable(program);
    if (program.isEmpty() || !QFileInfo(program).isExecutable() || QFileInfo(program).isDir()) {
        return fail(QStringLiteral("Could not start shell: %1 is not an executable.").arg(arguments.first()));
    }

    const QString requestedDirectory = options.workingDirectory.trimmed();
    QString workingDirectory = QDir::homePath();
    if (!requestedDirectory.isEmpty()) {
        if (!QFileInfo(requestedDirectory).isDir()) {
            return fail(QStringLiteral("Working directory is missing or not a directory: %1").arg(requestedDirectory));
        }
        workingDirectory = requestedDirectory;
    }

    // Allocate everything before fork().
    const QByteArray programPath = QFile::encodeName(program);
    const QByteArray directory = QFile::encodeName(workingDirectory);
    std::vector<QByteArray> argumentBytes;
    for (const QString &argument : arguments) {
        argumentBytes.push_back(argument.toUtf8());
    }
    std::vector<QByteArray> environmentBytes = terminalEnvironment(options.colorFgBg, options.environment);
    const std::vector<char *> argv = pointers(argumentBytes);
    const std::vector<char *> envp = pointers(environmentBytes);

    int ioError = 0;
    if (!multiplexer()->ensureOpen(&ioError)) {
        return fail(systemErrorMessage(QStringLiteral("Could not start terminal I/O:"), ioError));
    }

    auto impl = std::make_shared<Impl>();
    int errorPipe[2] = {-1, -1};
    if (pipe(errorPipe) != 0) return fail(systemErrorMessage(QStringLiteral("Could not start shell:"), errno));
    setDescriptorFlags(errorPipe[0], false);
    setDescriptorFlags(errorPipe[1], false);

    struct winsize size{};
    size.ws_col = static_cast<unsigned short>(std::clamp(options.columns, 1, int(USHRT_MAX)));
    size.ws_row = static_cast<unsigned short>(std::clamp(options.rows, 1, int(USHRT_MAX)));
    int master = -1;
    const pid_t pid = forkpty(&master, nullptr, nullptr, &size);
    if (pid == 0) execChild(programPath.constData(), argv.data(), envp.data(), directory.constData(), errorPipe[1]);
    ::close(errorPipe[1]);
    if (pid < 0) {
        const int error = errno;
        ::close(errorPipe[0]);
        return fail(systemErrorMessage(QStringLiteral("Could not create pseudo terminal:"), error));
    }
    impl->master = master;
    impl->pid = pid;
    setDescriptorFlags(master, true);

    // Close-on-exec pipe: EOF means exec succeeded, else carries child errno.
    int childError = 0;
    ssize_t received = 0;
    do {
        received = ::read(errorPipe[0], &childError, sizeof childError);
    } while (received < 0 && errno == EINTR);
    ::close(errorPipe[0]);
    if (received == ssize_t(sizeof childError)) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        return fail(systemErrorMessage(QStringLiteral("Could not start shell:"), childError));
    }

    impl->outputCallback = std::move(outputCallback);
    impl->exitCallback = std::move(exitCallback);
    impl->running = true;
    std::atomic_store(&m_impl, impl);
    if (!multiplexer()->registerSession(impl, &ioError)) {
        std::atomic_store(&m_impl, std::shared_ptr<Impl>());
        impl->running = false;
        kill(pid, SIGKILL);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        return fail(systemErrorMessage(QStringLiteral("Could not start terminal I/O:"), ioError));
    }
    if (impl->tryReapNonBlocking()) {
        multiplexer()->notifyExited(impl);
    }
    return true;
}

bool MacPtyProcess::write(const QByteArray &bytes, TerminalInputKind kind)
{
    const auto impl = std::atomic_load(&m_impl);
    if (!impl || bytes.isEmpty() || !impl->running) return false;
    const std::lock_guard<std::mutex> lock(impl->mutex);
    if (impl->stopping || impl->writesClosed || bytes.size() > kMaximumPendingWriteBytes
        || impl->pendingWriteBytes + bytes.size() > kMaximumPendingWriteBytes) {
        return false;
    }
    impl->pendingWrites.push_back({bytes, kind});
    impl->pendingWriteBytes += bytes.size();
    impl->pumpWrites();
    return true;
}

bool MacPtyProcess::cancelPendingWritesAndInterrupt()
{
    const auto impl = std::atomic_load(&m_impl);
    if (!impl || !impl->running) return false;
    const std::lock_guard<std::mutex> lock(impl->mutex);
    if (impl->stopping || impl->writesClosed) return false;
    QByteArray control;
    if (impl->bracketedPasteInFlight) control.append("\x1b[201~", 6);
    control.append(char(0x03));
    impl->bracketedPasteInFlight = false;
    impl->pendingWrites.erase(
        std::remove_if(impl->pendingWrites.begin(), impl->pendingWrites.end(),
                       [](const Impl::PendingWrite &write) { return write.kind != TerminalInputKind::Protocol; }),
        impl->pendingWrites.end());
    impl->pendingWriteBytes = control.size();
    for (const auto &write : impl->pendingWrites) impl->pendingWriteBytes += write.bytes.size();
    impl->pendingWrites.push_front({std::move(control), TerminalInputKind::Protocol});
    impl->pumpWrites();
    return true;
}

void MacPtyProcess::requestResize(int columns, int rows)
{
    const auto impl = std::atomic_load(&m_impl);
    if (!impl || !impl->running) return;
    struct winsize size{};
    size.ws_col = static_cast<unsigned short>(std::clamp(columns, 1, int(USHRT_MAX)));
    size.ws_row = static_cast<unsigned short>(std::clamp(rows, 1, int(USHRT_MAX)));
    const std::lock_guard<std::mutex> lock(impl->masterMutex);
    if (impl->master >= 0 && ioctl(impl->master, TIOCSWINSZ, &size) != 0) {
        qWarning("TIOCSWINSZ(%d x %d) failed: %s", columns, rows, std::strerror(errno));
    }
}

bool MacPtyProcess::prefersNonBlockingOutput() const
{
    return true;
}

void MacPtyProcess::setReadPaused(bool paused)
{
    const auto impl = std::atomic_load(&m_impl);
    if (!impl || !impl->running) return;
    multiplexer()->setMasterReadEnabled(impl.get(), !paused);
}

void MacPtyProcess::stop()
{
    if (const auto impl = std::atomic_exchange(&m_impl, std::shared_ptr<Impl>())) impl->shutdown();
}

bool MacPtyProcess::isRunning() const
{
    const auto impl = std::atomic_load(&m_impl);
    return impl && impl->running;
}

qsizetype MacPtyProcess::pendingWriteBytes() const
{
    const auto impl = std::atomic_load(&m_impl);
    if (!impl) return 0;
    const std::lock_guard<std::mutex> lock(impl->mutex);
    return impl->pendingWriteBytes + impl->writeInFlight.size() - impl->writeOffset;
}

quint32 MacPtyProcess::processId() const
{
    const auto impl = std::atomic_load(&m_impl);
    return impl && impl->running ? quint32(impl->pid) : 0;
}

QList<quint32> MacPtyProcess::jobProcessIds() const
{
    return {};
}

std::unique_ptr<TerminalProcess> createPlatformTerminalProcess()
{
    return std::make_unique<MacPtyProcess>();
}

void setPreferSystemConsoleHost(bool) {}

} // namespace span::terminal
