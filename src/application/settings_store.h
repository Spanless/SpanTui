#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QRect>
#include <QTimer>

class SessionModel;

namespace span::application {

class SettingsStore final : public QObject {
    Q_OBJECT

public:
    enum class Mode {
        Workspace,
        ReadOnly,
    };

    explicit SettingsStore(QObject *parent = nullptr);
    ~SettingsStore() override;

    bool open(Mode mode = Mode::Workspace);
    bool readOnly() const { return m_readOnly; }
    QString databasePath() const { return m_databasePath; }
    void setDatabasePathForTesting(const QString &path) { m_databasePath = path; }

    QString value(const QString &key, const QString &fallback = QString()) const;
    void setValue(const QString &key, const QString &value);
    bool flush();
    void saveNow();
    int persistenceQueueDepth() const
    {
        return (m_pending.isEmpty() && !m_sessionsDirty && !m_activeSessionFlagsDirty) ? 0 : 1;
    }

    QString workspaceLayoutJson() const;
    void setWorkspaceLayoutJson(const QString &json);
    QRect windowGeometry() const;
    bool windowMaximized() const;
    void saveWindowGeometry(int x, int y, int width, int height, bool maximized);

    void setSessionModel(SessionModel *model);
    bool saveSessionsNow();

signals:
    void errorOccurred(const QString &message);

private:
    class Transaction;

    bool openDatabase();
    void closeDatabase();
    bool loadCache();
    bool loadSessions();
    void scheduleSaveSessions();
    void scheduleSaveActiveSessionFlags();
    bool saveSessions();
    bool saveActiveSessionFlags();
    bool writeValue(const QString &key, const QString &value);

    QString m_databasePath;
    QString m_connectionName;
    QHash<QString, QString> m_cache;
    QList<QPair<QString, QString>> m_pending;
    QTimer m_saveTimer;
    SessionModel *m_sessionModel = nullptr;
    bool m_open = false;
    bool m_readOnly = false;
    bool m_sessionsLoaded = false;
    bool m_sessionsDirty = false;
    bool m_activeSessionFlagsDirty = false;
};

}
