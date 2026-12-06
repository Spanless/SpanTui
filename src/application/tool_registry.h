#pragma once

#include "core/external_tools.h"

#include <QAbstractListModel>
#include <QFuture>
#include <QFutureWatcher>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVector>

class QProcess;

namespace span::application {

class WorkspaceSettings;

class ToolRegistry final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(bool gitAvailable READ gitAvailable NOTIFY availabilityChanged FINAL)
    Q_PROPERTY(bool sshAvailable READ sshAvailable NOTIFY availabilityChanged FINAL)
    Q_PROPERTY(bool sftpAvailable READ sftpAvailable NOTIFY availabilityChanged FINAL)
    Q_PROPERTY(bool tailscaleAvailable READ tailscaleAvailable NOTIFY availabilityChanged FINAL)
    Q_PROPERTY(bool checking READ checking NOTIFY checkingChanged FINAL)

public:
    enum class Status {
        Checking,
        Available,
        Missing,
        Outdated,
        Broken,
        InvalidOverride,
    };

    enum Role {
        ToolIdRole = Qt::UserRole + 1,
        StatusRole,
        VersionRole,
        PathRole,
        OverrideRole,
        MinimumVersionRole,
    };

    explicit ToolRegistry(WorkspaceSettings *settings, QObject *parent = nullptr);
    ~ToolRegistry() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool gitAvailable() const;
    bool sshAvailable() const;
    bool sftpAvailable() const;
    bool tailscaleAvailable() const;
    bool checking() const;
    bool available(span::core::ExternalTool tool) const;
    Status status(span::core::ExternalTool tool) const;

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void setOverridePath(const QString &toolId, const QString &path);
    Q_INVOKABLE void setOverrideUrl(const QString &toolId, const QUrl &url);

    static QString parseVersion(span::core::ExternalTool tool, const QByteArray &output);
    static bool meetsMinimum(span::core::ExternalTool tool, const QString &version);

signals:
    void availabilityChanged();
    void checkingChanged();
    void executableChanged(span::core::ExternalTool tool);

private:
    struct Entry {
        span::core::ExternalTool tool;
        Status status = Status::Missing;
        QString path;
        QString version;
        QPointer<QProcess> probe;
        QString published;
        bool publishedOnce = false;
    };

    struct ResolvedTool {
        span::core::ExternalTool tool;
        Status status = Status::Missing;
        QString path;
    };

    void applyResolved(quint64 generation, const QVector<ResolvedTool> &resolved);
    void startProbe(Entry &entry);
    void finishProbe(span::core::ExternalTool tool, QProcess *probe, bool ran);
    void publish(Entry &entry);
    void updateRow(span::core::ExternalTool tool);
    Entry &entry(span::core::ExternalTool tool);
    const Entry &entry(span::core::ExternalTool tool) const;
    quint32 availabilityBits() const;
    void settle(bool wasChecking, quint32 availableWas);

    WorkspaceSettings *m_settings = nullptr;
    QVector<Entry> m_entries;
    quint64 m_resolveGeneration = 0;
    bool m_resolving = false;
    bool m_refreshedOnce = false;
    QFuture<QVector<ResolvedTool>> m_resolveJob;
    QPointer<QFutureWatcher<QVector<ResolvedTool>>> m_resolveWatcher;
};

}
