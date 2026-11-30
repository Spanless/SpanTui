#pragma once

#include <QtGlobal>

namespace span::terminal {

class TerminalPresentationScheduler final {
public:
    enum class Release : quint8 { None, SynchronizedStall, ImplicitRedraw };

    struct Decision {
        bool publish = false;
        qint64 recheckAtMs = -1;
        bool forcedCut = false;
        Release released = Release::None;
    };

    void setFrameIntervalMs(int intervalMs);

    void markDirty(qint64 nowMs);
    bool dirty() const { return m_dirty; }
    void requestImmediate() { m_immediate = true; }

    void outputConsumed(qint64 nowMs, bool endsWrite);
    void synchronizedBegin(qint64 nowMs);
    void synchronizedEnd(qint64 nowMs);
    void redrawBegin(qint64 nowMs);
    void repaintExpected(qint64 nowMs);
    void resetProtocol();

    Decision evaluate(qint64 nowMs, bool outputPending);
    void published(qint64 nowMs);

    bool deferred() const;
    bool synchronizedActive() const { return m_sync == Sync::Explicit; }

private:
    enum class Sync : quint8 {
        Inactive,
        Explicit,
        ForcedReleased,
        Implicit,
    };

    bool repaintSettling(qint64 nowMs);

    int m_frameIntervalMs = 16;
    bool m_dirty = false;
    bool m_immediate = false;
    bool m_atCutPoint = true;
    Sync m_sync = Sync::Inactive;
    qint64 m_dirtySinceMs = -1;
    qint64 m_lastPublishMs = -1;
    qint64 m_lastOutputMs = -1;
    qint64 m_syncActivityMs = -1;
    qint64 m_redrawStartMs = -1;
    qint64 m_settleUntilMs = -1;
    qint64 m_settleHoldStartMs = -1;
};

} // namespace span::terminal
