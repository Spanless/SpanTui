#pragma once

#include "terminal/api/terminal_session.h"

#include <QObject>
#include <QColor>
#include <QHash>
#include <QList>
#include <QVector>
#include <QVariantList>
#include <QVariantMap>

namespace span::terminal {

struct TerminalSessionSpec {
    QString id;
    QString cwd;
    QString commandLine;
    QVariantMap environment;
};

class TerminalManager final : public QObject {
    Q_OBJECT
    Q_PROPERTY(span::terminal::TerminalSession *activeSession READ activeSession NOTIFY activeSessionChanged FINAL)

public:
    explicit TerminalManager(QObject *parent = nullptr, TerminalSession::ProcessFactory processFactory = {});
    ~TerminalManager() override;

    TerminalSession *activeSession() const;
    int sessionCount() const;
    int runningSessionCount() const;
    qsizetype pendingInputBytes() const;
    qsizetype pendingOutputBytes() const;
    QList<TerminalSession *> sessions() const;
    template <typename Visitor>
    void forEachSession(Visitor &&visitor) const
    {
        for (auto *session : m_sessions) {
            visitor(session);
        }
    }

    Q_INVOKABLE span::terminal::TerminalSession *createSession(const QString &id, const QString &cwd,
                                                               const QVariantMap &options = {});
    Q_INVOKABLE span::terminal::TerminalSession *session(const QString &id) const;
    Q_INVOKABLE void closeSession(const QString &id);
    Q_INVOKABLE void setActiveSession(const QString &id);
    Q_INVOKABLE void restartSession(const QString &id);
    void synchronize(const QVector<TerminalSessionSpec> &sessions);
    Q_INVOKABLE QString sessionTitle(const QString &id) const;
    // Applied at create time so COLORFGBG and OSC 10/11/4 exist before a view binds.
    void setSurfaceColors(const QColor &foreground,
                          const QColor &background,
                          const QVector<QColor> &ansiPalette);

signals:
    void activeSessionChanged();
    void sessionStatesChanged();
    void errorOccurred(const QString &message);
    void notificationRequested(const QString &sessionId, const QString &title,
                               const QString &body);
    void progressChanged(const QString &sessionId);

private:
    void connectSession(TerminalSession *session);
    void applySurfaceColors(TerminalSession *session) const;

    TerminalSession::ProcessFactory m_processFactory;
    QHash<QString, TerminalSession *> m_sessions;
    QString m_activeId;
    QColor m_surfaceForeground;
    QColor m_surfaceBackground;
    QVector<QColor> m_ansiPalette;
};

} // namespace span::terminal
