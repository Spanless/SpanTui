#pragma once

#include "application/application_constants.h"

#include <QObject>
#include <QPointer>
#include <QVariantMap>

namespace span::application {

class SettingsStore;

class WorkspaceSettings final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString scriptRunMode READ scriptRunMode WRITE setScriptRunMode NOTIFY scriptRunModeChanged FINAL)
    Q_PROPERTY(QString renderMode READ renderMode WRITE setRenderMode NOTIFY renderModeChanged FINAL)
    Q_PROPERTY(int performanceMonitorIntervalSeconds READ performanceMonitorIntervalSeconds WRITE
                   setPerformanceMonitorIntervalSeconds NOTIFY performanceMonitorIntervalChanged FINAL)
    Q_PROPERTY(QVariantMap shortcutOverrides READ shortcutOverrides NOTIFY shortcutOverridesChanged FINAL)
    Q_PROPERTY(QVariantMap toolPathOverrides READ toolPathOverrides NOTIFY toolPathOverridesChanged FINAL)
    Q_PROPERTY(QString worktreeRoot READ worktreeRoot WRITE setWorktreeRoot NOTIFY worktreeRootChanged FINAL)

public:
    explicit WorkspaceSettings(SettingsStore *store = nullptr, QObject *parent = nullptr);

    void load();

    QString scriptRunMode() const { return m_scriptRunMode; }
    QString renderMode() const { return m_renderMode; }
    int performanceMonitorIntervalSeconds() const { return m_performanceMonitorIntervalSeconds; }
    QVariantMap shortcutOverrides() const { return m_shortcutOverrides; }
    QVariantMap toolPathOverrides() const { return m_toolPathOverrides; }
    QString worktreeRoot() const { return m_worktreeRoot; }

    void setScriptRunMode(const QString &value);
    void setRenderMode(const QString &value);
    void setPerformanceMonitorIntervalSeconds(int value);
    void setShortcutOverrides(const QVariantMap &value);
    void setToolPathOverrides(const QVariantMap &value);
    void setWorktreeRoot(const QString &value);

signals:
    void scriptRunModeChanged();
    void renderModeChanged();
    void performanceMonitorIntervalChanged();
    void shortcutOverridesChanged();
    void toolPathOverridesChanged();
    void worktreeRootChanged();

private:
    void store(const QString &key, const QString &value);

    QPointer<SettingsStore> m_store;
    QString m_scriptRunMode = kScriptRunProjectSession;
    QString m_renderMode = kRenderAuto;
    int m_performanceMonitorIntervalSeconds = kMonitorIntervalDefaultSeconds;
    QVariantMap m_shortcutOverrides;
    QVariantMap m_toolPathOverrides;
    QString m_worktreeRoot;
};

}
