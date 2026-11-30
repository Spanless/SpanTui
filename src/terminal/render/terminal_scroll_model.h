#pragma once

#include <QtGlobal>

namespace span::terminal {

class TerminalScrollModel final {
public:
    bool setRange(qint64 firstLine, qint64 liveTop);
    qint64 firstLine() const { return m_firstLine; }
    qint64 liveTop() const { return m_liveTop; }

    double top() const { return m_top; }
    bool atBottom() const { return m_following; }
    double offset() const { return double(m_liveTop) - m_top; }

    bool scrollTo(double top);
    bool scrollToBottom();
    bool animateBy(double lines, qint64 nowMs);
    bool advance(qint64 nowMs);
    bool animating() const { return m_animating; }
    void setAnimated(bool animated);
    void reset();

private:
    double clamped(double top) const;
    bool moveTo(double top);

    qint64 m_firstLine = 0;
    qint64 m_liveTop = 0;
    double m_top = 0;
    bool m_following = true;
    bool m_animated = true;
    bool m_animating = false;
    double m_target = 0;
    bool m_targetBottom = false;
    qint64 m_lastMs = 0;
};

} // namespace span::terminal
