#include "terminal/core/terminal_presentation_scheduler.h"

#include "terminal/terminal_constants.h"

#include <algorithm>

namespace span::terminal {

void TerminalPresentationScheduler::setFrameIntervalMs(int intervalMs) {
    m_frameIntervalMs = std::max(1, intervalMs);
}

void TerminalPresentationScheduler::markDirty(qint64 nowMs) {
    if (m_dirty) return;
    m_dirty = true;
    m_dirtySinceMs = nowMs;
}

void TerminalPresentationScheduler::outputConsumed(qint64 nowMs, bool endsWrite) {
    m_lastOutputMs = nowMs;
    m_atCutPoint = endsWrite;
    // Streaming a large 2026 frame through a slow PTY is not a stall.
    if (m_sync == Sync::Explicit) m_syncActivityMs = nowMs;
}

void TerminalPresentationScheduler::synchronizedBegin(qint64 nowMs) {
    // DECSET 2026 is a state setter; supersedes forced-release and implicit redraw.
    if (m_sync == Sync::Explicit) return;
    m_sync = Sync::Explicit;
    m_syncActivityMs = nowMs;
}

void TerminalPresentationScheduler::synchronizedEnd(qint64 nowMs) {
    // Stray empty 2026 pair from inbox ConPTY must not end an ED3 implicit redraw.
    if (m_sync == Sync::Implicit) return;
    if (m_sync != Sync::Explicit) {
        m_sync = Sync::Inactive;
        return;
    }
    m_sync = Sync::Inactive;
    m_atCutPoint = true;
    markDirty(nowMs);
}

void TerminalPresentationScheduler::redrawBegin(qint64 nowMs) {
    // Keep original cap across repeated ED3s so continuous resize drags still present.
    if (m_sync == Sync::Explicit) return;
    if (m_sync != Sync::Implicit) {
        m_sync = Sync::Implicit;
        m_redrawStartMs = nowMs;
    }
    m_lastOutputMs = nowMs;
}

void TerminalPresentationScheduler::repaintExpected(qint64 nowMs) {
    m_settleUntilMs = nowMs + kRepaintSettleWindowMs;
    m_settleHoldStartMs = -1;
}

void TerminalPresentationScheduler::resetProtocol() {
    m_sync = Sync::Inactive;
    m_atCutPoint = true;
    m_settleUntilMs = -1;
    m_settleHoldStartMs = -1;
}

bool TerminalPresentationScheduler::deferred() const {
    return m_sync == Sync::Explicit || m_sync == Sync::Implicit;
}

bool TerminalPresentationScheduler::repaintSettling(qint64 nowMs) {
    if (m_settleUntilMs < 0) return false;
    if (nowMs < m_settleUntilMs) return true;
    m_settleUntilMs = -1;
    return false;
}

TerminalPresentationScheduler::Decision
TerminalPresentationScheduler::evaluate(qint64 nowMs, bool outputPending) {
    Decision decision;
    if (m_sync == Sync::Explicit) {
        const qint64 stallAt = m_syncActivityMs + kSynchronizedStallMs;
        if (nowMs < stallAt) {
            decision.recheckAtMs = stallAt;
            return decision;
        }
        m_sync = Sync::ForcedReleased;
        decision.released = Release::SynchronizedStall;
        markDirty(nowMs);
    } else if (m_sync == Sync::Implicit) {
        const qint64 capAt = m_redrawStartMs + kImplicitRedrawMaxHoldMs;
        const qint64 quietAt = m_lastOutputMs + kImplicitRedrawQuietMs;
        if (nowMs < capAt && (outputPending || nowMs < quietAt)) {
            decision.recheckAtMs =
                std::min(capAt, quietAt > nowMs ? quietAt : nowMs + kImplicitRedrawQuietMs);
            return decision;
        }
        m_sync = Sync::Inactive;
        decision.released = Release::ImplicitRedraw;
        markDirty(nowMs);
        m_immediate = true;
    }

    if (!m_dirty) return decision;
    if (m_immediate) {
        decision.publish = true;
        return decision;
    }

    qint64 dueAt = 0;
    if (repaintSettling(nowMs)) {
        if (m_settleHoldStartMs < 0) m_settleHoldStartMs = nowMs;
        dueAt = std::min(std::max(m_lastOutputMs, m_dirtySinceMs) + kRepaintQuietMs,
                         m_settleHoldStartMs + kRepaintMaxHoldMs);
    } else {
        dueAt = m_lastPublishMs < 0 ? nowMs : m_lastPublishMs + m_frameIntervalMs;
        if (!m_atCutPoint) {
            dueAt = std::max(dueAt, m_dirtySinceMs + kMidWriteHoldMs);
            decision.forcedCut = true;
        }
    }
    if (nowMs >= dueAt) {
        decision.publish = true;
    } else {
        decision.recheckAtMs = dueAt;
        decision.forcedCut = false;
    }
    return decision;
}

void TerminalPresentationScheduler::published(qint64 nowMs) {
    m_lastPublishMs = nowMs;
    m_dirty = false;
    m_dirtySinceMs = -1;
    m_immediate = false;
    m_settleHoldStartMs = -1;
}

} // namespace span::terminal
