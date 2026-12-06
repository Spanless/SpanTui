#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

class QGuiApplication;

namespace span::application {

class IdleGovernor final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool idle READ idle NOTIFY idleChanged FINAL)

public:
    explicit IdleGovernor(QObject *parent = nullptr);

    bool idle() const;
    void setInputTimeoutMs(int ms);

    void attach(QGuiApplication *app);

    void noteActivity();
    void setApplicationActive(bool active);

    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void idleChanged();

private:
    void onInputTimeout();
    void recomputeIdle();

    QTimer m_inputTimer;
    QElapsedTimer m_lastActivity;
    int m_inputTimeoutMs = 30000;
    bool m_applicationActive = true;
    bool m_inputTimedOut = false;
    bool m_idle = false;
};

}
