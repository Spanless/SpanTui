#pragma once

#include "core/operation_outcome.h"
#include "platform/directory_change_watcher.h"

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#include <functional>

// Not final: qml_types.h derives from this for QML registration.
class FileTreeModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged FINAL)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY canUndoChanged FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged FINAL)

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        PathRole,
        DirectoryRole,
        DepthRole,
        ExpandedRole,
        RootRole,
        GitStatusRole,
        AggregateGitStatusRole,
        CategoryRole,
        LoadingRole,
        RevealedRole
    };

    explicit FileTreeModel(QObject *parent = nullptr);
    ~FileTreeModel() override;

    static int mountedChildLimit();

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString rootPath() const;
    QString errorMessage() const;
    bool canUndo() const;
    bool busy() const;
    int nodeCount() const;
    void setWatchActive(bool active);
    bool watchActive() const;
    void setTrashRootForTesting(const QString &path);
    void setCopyMovesForTesting(bool enabled);
    void setWatchCoalesceIntervalForTesting(int milliseconds);
    static QString defaultTrashRoot();
    static bool purgeTrash(const QString &trashRoot);

    Q_INVOKABLE void setRootPath(const QString &path);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void toggleExpanded(int row);
    Q_INVOKABLE void createFile(const QString &parentPath, const QString &name);
    Q_INVOKABLE void createFolder(const QString &parentPath, const QString &name);
    Q_INVOKABLE void renamePath(const QString &path, const QString &newName);
    Q_INVOKABLE void deletePath(const QString &path);
    Q_INVOKABLE void undoLastDelete();
    Q_INVOKABLE void clearError();
    Q_INVOKABLE void openPathExternally(const QString &path);
    Q_INVOKABLE int rowForPath(const QString &path) const;
    Q_INVOKABLE bool canRunInProjectTerminal(int row) const;
    Q_INVOKABLE QString projectTerminalCommand(int row) const;
    QStringList independentTerminalArguments(int row) const;
    Q_INVOKABLE bool runInIndependentTerminal(int row);
    Q_INVOKABLE void setGitStatusMap(const QVariantMap &statuses, const QString &repositoryRoot);
    QString gitStatusForPath(const QString &path) const;

signals:
    void errorMessageChanged();
    void canUndoChanged();
    void busyChanged();
    void progressStarted(const QString &title);
    void progressChanged(qreal fraction, const QString &detail);
    void progressFinished(span::core::OperationOutcome outcome,
                          const QString &detail);
    void operationCompleted(const QString &message);
    void pathRenamed(const QString &oldPath, const QString &newPath);
    void pathDeleted(const QString &path);
    void pathRestored(const QString &path);

private:
    void clearRoot();

    struct Node {
        QString name;
        QString path;
        QString category;
        QString relRepoPath;
        QString gitStatus;
        QString aggregateGitStatus;
        bool isDir = false;
        bool expanded = false;
        bool loaded = false;
        int depth = 0;
        bool isRoot = false;
        bool loading = false;
        quint64 loadToken = 0;
        bool keepMounted = false;
        bool revealed = true;
    };

    struct DeleteOperation {
        QString originalPath;
        QString trashPath;
    };

    struct SelfMutation {
        QString path;
        qint64 expiresMs = 0;
        bool subtree = false;
    };

    static QVector<Node> readChildrenForRoot(const QString &path, int depth,
                                             const QString &rootPath);
    int descendantEnd(int row) const;
    bool pathIsInsideRoot(const QString &path) const;
    void loadChildren(int row);
    void beginAsyncLoad();
    void endAsyncLoad();
    void setError(const QString &message);
    void setBusy(bool value);
    bool validateName(const QString &name) const;
    QString newChildPath(const QString &parentPath, const QString &name);
    void movePathAsync(const QString &from, const QString &to,
                       std::function<void(bool)> completion);
    void refreshPreservingExpansion(bool reportBusy = true);
    void refreshDirtyDirectories(QSet<QString> dirtyDirs, bool reportBusy = false);
    void clearQueuedDirtyRefresh();
    void applyDirtyDirectories(const QHash<QString, QVector<Node>> &childrenByDir);
    void recordSelfMutation(const QString &path, bool subtree = false);
    void beginSelfMove(const QString &path, bool subtree);
    void endSelfMove(const QString &path, bool ok, bool subtree);
    bool consumeSelfMutation(const QString &normalizedFullPath);
    QSet<QString> mountedDirectoryPaths() const;
    void updateDescendantReveal(int parentRow);
    static void computeReveal(QVector<Node> &nodes, int parentRow, int end);
    void applyKeepMounted(int row, int childCount);
    void collapseRemovingDescendants(int row);
    static QVector<Node> buildMountedTree(const QString &rootPath,
                                          const QSet<QString> &expanded,
                                          const QSet<QString> &mounted);
    static bool sameTreeStructure(const QVector<Node> &left,
                                  const QVector<Node> &right);
    void insertNodes(int row, QVector<Node>::const_iterator first, QVector<Node>::const_iterator last);
    void applyRebuiltTree(QVector<Node> nodes);
    void scheduleWatchedRefresh();
    void flushWatchedRefresh();
    void onWatchedPathsChanged(const QStringList &relativePaths);
    QString relativeRepositoryPath(const QString &path) const;
    QString gitStatusForRelative(const QString &relative) const;
    QString aggregateGitStatusForRelative(const QString &relative, const QString &directStatus) const;
    void populateNodeGitStatus(Node &node) const;
    void rebuildAggregateGitStatuses();
    static int gitStatusPriority(const QString &status);

    QVector<Node> m_nodes;
    QVector<DeleteOperation> m_deleteStack;
    QString m_rootPath;
    QString m_errorMessage;
    bool m_busy = false;
    bool m_progressFailed = false;
    QString m_progressTitle;
    QString m_trashRootForTesting;
    bool m_copyMovesForTesting = false;
    QString m_repositoryRoot;
    QString m_repositoryRootPrefix;
    QHash<QString, QString> m_gitStatuses;
    QHash<QString, QString> m_aggregateStatuses;
    quint64 m_loadGeneration = 0;
    quint64 m_watchGeneration = 0;
    quint64 m_dirtyRefreshGeneration = 0;
    int m_pendingAsyncLoads = 0;
    int m_pendingSilentRebuilds = 0;
    bool m_dirtyRefreshInFlight = false;
    bool m_queuedDirtyReportBusy = false;
    QSet<QString> m_queuedDirtyDirs;
    bool m_watchActive = true;
    bool m_dirtyWhilePaused = false;
    bool m_watchFullRebuild = false;
    QSet<QString> m_dirtyWatchDirs;
    QElapsedTimer m_selfMutationClock;
    QVector<SelfMutation> m_selfMutations;
    QVector<SelfMutation> m_activeMoveMutations;
    span::platform::DirectoryChangeWatcher m_watcher;
    QTimer m_watchCoalesce;
};
