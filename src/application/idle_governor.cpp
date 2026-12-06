#include "application/idle_governor.h"

#include <QEvent>
#include <QGuiApplication>

#include <algorithm>

namespace span::application {

IdleGovernor::IdleGovernor(QObject *parent)
    : QObject(parent)
{
    m_inputTimer.setSingleShot(true);
    m_inputTimer.setTimerType(Qt::CoarseTimer);
    m_inputTimer.setInterval(m_inputTimeoutMs);
    connect(&m_inputTimer, &QTimer::timeout, this, &IdleGovernor::onInputTimeout);
    m_lastActivity.start();
    m_inputTimer.start();
}

bool IdleGovernor::idle() const { return m_idle; }

void IdleGovernor::setInputTimeoutMs(int ms)
{
    if (ms <= 0) {
        return;
    }
    m_inputTimeoutMs = ms;
    m_inputTimer.setInterval(ms);
    if (m_inputTimer.isActive()) {
        m_lastActivity.restart();
        m_inputTimer.start(ms);
    }
}

void IdleGovernor::attach(QGuiApplication *app)
{
    if (!app) {
        return;
    }
    app->installEventFilter(this);
    setApplicationActive(app->applicationState() == Qt::ApplicationActive);
    connect(app, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
        setApplicationActive(state == Qt::ApplicationActive);
    });
}

void IdleGovernor::noteActivity()
{
    m_lastActivity.restart();
    if (m_inputTimedOut || !m_inputTimer.isActive()) {
        m_inputTimedOut = false;
        m_inputTimer.start(m_inputTimeoutMs);
    }
    recomputeIdle();
}

void IdleGovernor::onInputTimeout()
{
    const qint64 elapsed = m_lastActivity.isValid() ? std::max<qint64>(0, m_lastActivity.elapsed()) : m_inputTimeoutMs;
    const qint64 remaining = static_cast<qint64>(m_inputTimeoutMs) - elapsed;
    if (remaining > 0) {
        m_inputTimer.start(static_cast<int>(remaining));
        return;
    }
    m_inputTimedOut = true;
    recomputeIdle();
}

void IdleGovernor::setApplicationActive(bool active)
{
    if (m_applicationActive == active) {
        return;
    }
    m_applicationActive = active;
    if (active) {
        noteActivity();
        return;
    }
    recomputeIdle();
}

bool IdleGovernor::eventFilter(QObject *watched, QEvent *event)
{
    Q_UNUSED(watched);
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseMove:
    case QEvent::Wheel:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TabletPress:
        noteActivity();
        break;
    default:
        break;
    }
    return false;
}

void IdleGovernor::recomputeIdle()
{
    const bool next = !m_applicationActive || m_inputTimedOut;
    if (next == m_idle) {
        return;
    }
    m_idle = next;
    emit idleChanged();
}

}
