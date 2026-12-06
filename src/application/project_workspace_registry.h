#pragma once

#include <QAbstractListModel>
#include <QFuture>
#include <QFutureWatcher>
#include <QHash>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <QVariantList>

#include <atomic>
#include <memory>

namespace span::application {

class ProjectContext;

class ProjectWorkspaceRegistry final : public QAbstractListModel {
    Q_OBJECT
    Q_MOC_INCLUDE("application/project_context.h")
    Q_PROPERTY(int count READ count NOTIFY projectsChanged FINAL)
    Q_PROPERTY(bool needsInitialProject READ needsInitialProject NOTIFY projectsChanged FINAL)

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        PathRole,
        ExpandedRole,
        AvailableRole,
        WorktreesRole,
        BranchRole,
    };

    explicit ProjectWorkspaceRegistry(QString databasePath, QObject *parent = nullptr);
    ~ProjectWorkspaceRegistry() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const;
    bool needsInitialProject() const;
    QStringList projectPaths() const;
    bool contains(const QString &projectPath) const;
    QString canonicalProjectPath(const QString &path) const;
    QString registeredPath(const QString &path) const;
    Q_INVOKABLE bool isAvailable(const QString &projectPath) const;
    Q_INVOKABLE QString parentProject(const QString &projectPath) const;
    QStringList worktreePaths(const QString &projectPath) const;
    Q_INVOKABLE bool isGitRepository(const QString &projectPath) const;
    Q_INVOKABLE QVariantList unlistedWorktrees(const QString &projectPath) const;

    Q_INVOKABLE bool addProject(const QString &path);
    Q_INVOKABLE bool addProjectUrl(const QUrl &url);
    Q_INVOKABLE bool removeProject(const QString &projectPath);
    Q_INVOKABLE bool setExpanded(const QString &projectPath, bool expanded);
    Q_INVOKABLE void refreshFolders();
    Q_INVOKABLE void refreshProject(const QString &projectPath);
    bool refreshing() const { return m_fullRefreshRunning || !m_singleRefreshRunning.isEmpty(); }
    ProjectContext *contextForProject(const QString &projectPath);
    void setIdle(bool idle);
    void setGitEnabled(bool enabled);
    void setForegroundProjects(const QStringList &projectPaths);

signals:
    void projectsChanged();
    void errorOccurred(const QString &message);
    void contextCreated(span::application::ProjectContext *context);

private:
    struct Project {
        QString name;
        QString path;
        QString parentPath;
        bool expanded = true;
        bool available = true;
        QString branch;
        QVector<Project> worktrees;
    };
    struct Location {
        int row = -1;
        int worktree = -1;
        bool valid() const { return row >= 0; }
    };
    struct FolderProbe {
        QString path;
        bool available = false;
        QString branch;
    };

    Location locate(const QString &projectPath) const;
    const Project *project(const Location &location) const;
    Project *project(const Location &location);
    void notifyRow(int row, const QList<int> &roles);
    static void sortWorktrees(QVector<Project> &worktrees);
    bool load();
    bool upsert(const Project &project);
    bool deleteRows(const QString &projectPath, bool withWorktrees);
    bool touchLastOpened(const QString &projectPath);
    void dropContext(const QString &projectPath);
    void startProbe(const QStringList &paths, bool fullRefresh);
    void applyProbeResults(quint64 generation, const QVector<FolderProbe> &results, bool fullRefresh,
                           const QString &singlePath);

    QString m_databasePath;
    QString m_connectionName;
    QVector<Project> m_projects;
    QHash<QString, QPointer<ProjectContext>> m_contexts;
    QSet<QString> m_foregroundProjects;
    bool m_idle = false;
    bool m_gitEnabled = true;
    quint64 m_nextProbeGeneration = 0;
    QHash<QString, quint64> m_pathProbeGeneration;
    QList<QFuture<QVector<FolderProbe>>> m_activeProbes;
    QList<QPointer<QFutureWatcher<QVector<FolderProbe>>>> m_probeWatchers;
    std::shared_ptr<std::atomic<bool>> m_canceled = std::make_shared<std::atomic<bool>>(false);
    bool m_fullRefreshRunning = false;
    bool m_fullRefreshQueued = false;
    QSet<QString> m_singleRefreshRunning;
    QSet<QString> m_singleRefreshQueued;
};

}
