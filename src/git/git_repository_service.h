#pragma once

#include "core/operation_outcome.h"
#include "git/git_diff_store.h"
#include "git/git_lane_scheduler.h"
#include "platform/directory_change_watcher.h"

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QSharedPointer>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

// Not final (nor GitRepositoryService): qml_types.h derives from both for QML registration.
class GitItemModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
public:
    enum Role { ItemRole = Qt::UserRole + 1 };

    explicit GitItemModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = {}) const override;
    int count() const;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    const QVariantList &items() const;
    Q_INVOKABLE QVariantMap itemAt(int row) const;
    bool replace(QVariantList items);
    void append(QVariantList items);
    void prepend(QVariantList items);
    void reset(QVariantList items);
    void setItem(int row, const QVariant &item);
    void setItems(int firstRow, const QVariantList &items);
    void clear();
    int rowOfHash(const QString &hash) const;

private:
    static QString identityKey(const QVariantMap &item);
    static bool uniqueIdentities(const QVariantList &items,
                                 QStringList *orderedIds,
                                 QSet<QString> *idSet);
    void invalidateHashRows();

    QVariantList m_items;
    mutable QHash<QString, int> m_hashRows;
    mutable bool m_hashRowsValid = false;
signals:
    void countChanged();
};

class GitRepositoryService : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY repositoryChanged FINAL)
    Q_PROPERTY(QString projectPath READ projectPath NOTIFY projectPathChanged FINAL)
    Q_PROPERTY(QString repositoryRoot READ repositoryRoot NOTIFY repositoryChanged FINAL)
    Q_PROPERTY(QString currentBranch READ currentBranch NOTIFY repositoryChanged FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged FINAL)
    Q_PROPERTY(bool historyViewLoading READ historyViewLoading NOTIFY busyChanged FINAL)
    Q_PROPERTY(bool commitViewLoading READ commitViewLoading NOTIFY busyChanged FINAL)
    Q_PROPERTY(bool changesViewLoading READ changesViewLoading NOTIFY busyChanged FINAL)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged FINAL)
    Q_PROPERTY(QString selectedCommit READ selectedCommit NOTIFY selectedCommitChanged FINAL)
    Q_PROPERTY(QVariantMap selectedCommitDetails READ selectedCommitDetails NOTIFY selectedCommitChanged FINAL)
    Q_PROPERTY(GitItemModel *branches READ branches CONSTANT FINAL)
    Q_PROPERTY(GitItemModel *worktrees READ worktrees CONSTANT FINAL)
    Q_PROPERTY(bool refsRefreshing READ refsRefreshing NOTIFY refsRefreshingChanged FINAL)
    Q_PROPERTY(GitItemModel *history READ history CONSTANT FINAL)
    Q_PROPERTY(GitItemModel *commitChanges READ commitChanges CONSTANT FINAL)
    Q_PROPERTY(GitItemModel *commitDiffFiles READ commitDiffFiles CONSTANT FINAL)
    Q_PROPERTY(int diffAdditions READ diffAdditions NOTIFY diffStatsChanged FINAL)
    Q_PROPERTY(int diffDeletions READ diffDeletions NOTIFY diffStatsChanged FINAL)
    Q_PROPERTY(QVariantMap worktreeChanges READ worktreeChanges NOTIFY worktreeChangesChanged FINAL)

public:
    explicit GitRepositoryService(QObject *parent = nullptr);
    ~GitRepositoryService() override;

    bool available() const;
    QString projectPath() const;
    QString repositoryRoot() const;
    QString currentBranch() const;
    bool busy() const;
    bool historyViewLoading() const;
    bool commitViewLoading() const;
    bool changesViewLoading() const;
    QString errorMessage() const;
    QString selectedCommit() const;
    QVariantMap selectedCommitDetails() const;
    GitItemModel *branches();
    GitItemModel *worktrees();
    bool refsRefreshing() const;
    GitItemModel *history();
    GitItemModel *commitChanges();
    GitItemModel *commitDiffFiles();
    int diffAdditions() const;
    int diffDeletions() const;
    QVariantMap worktreeChanges() const;
    int pollIntervalMs() const;
    void setIdle(bool idle);
    void setForeground(bool foreground);
    bool foreground() const;
    bool polling() const;
    void setPollIntervalForTesting(int milliseconds);

    struct GitNumstatEntry {
        int additions = 0;
        int deletions = 0;
        bool binary = false;
    };

    struct HistoryGraph {
        QStringList lanes;
        QHash<QString, int> lineColor;
        int colorCursor = 0;
    };

    Q_INVOKABLE void setProjectPath(const QString &path);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshRefs();
    Q_INVOKABLE void probeWorktreeChanges();
    Q_INVOKABLE void loadMoreHistory();
    bool historyHasMore() const;
    Q_INVOKABLE void clearError();
    Q_INVOKABLE void selectHistoryCommit(const QString &hash);
    QVariantMap statusMap() const;
    Q_INVOKABLE void requestBaseContent(const QString &absolutePath);
    Q_INVOKABLE void requestDiffLines(const QString &scope, const QStringList &paths);
    Q_INVOKABLE QVariant diffLines(const QString &scope, const QString &path);
    Q_INVOKABLE void requestCommitFileDiff(const QString &commitHash, const QString &path, const QString &oldPath = {});
    Q_INVOKABLE QVariant commitFileDiff(const QString &commitHash, const QString &path);
    Q_INVOKABLE bool hasWorkingChange(const QString &path) const;
    Q_INVOKABLE QVariantMap commitPreview(const QString &hash) const;
    Q_INVOKABLE void requestCommitPreview(const QString &hash);

    static QVariantMap parseStatus(const QByteArray &output, QVariantList *staged,
                                   QVariantList *working, QHash<QString, QString> *statuses);
    static QVariantList parseBranches(const QByteArray &output);
    static QVariantList parseWorktrees(const QByteArray &output);
    static QVariantList parseHistoryPage(const QByteArray &output, HistoryGraph *graph);
    static QVariantList parseNameStatus(const QByteArray &output);
    static QHash<QString, GitNumstatEntry> parseNumstat(const QByteArray &output);
    static void parseCommitDetails(const QByteArray &output, QString *bodyOut, QVariantList *filesOut);
    static QList<GitDiffFile> parseUnifiedDiffFiles(const QByteArray &output);
    static QVariantMap parseCommitPreview(const QByteArray &output);

signals:
    void repositoryChanged();
    void projectPathChanged();
    void busyChanged();
    void refsRefreshingChanged();
    void taskStarted(const QString &operation);
    void taskFinished(const QString &operation,
                      span::core::OperationOutcome outcome,
                      const QString &detail);
    void errorMessageChanged();
    void selectedCommitChanged();
    void statusMapChanged();
    void diffStatsChanged();
    void baseContentReady(const QString &absolutePath, const QString &text, bool existsInHead);
    void commitPreviewReady(const QString &hash, const QVariantMap &preview);
    void diffLinesChanged(const QString &scope, const QStringList &paths);
    void commitFileDiffChanged(const QString &commitHash, const QString &path);
    void worktreeChangesChanged();

public:
    static bool isSafeGitRef(const QString &ref);
    static bool isSafeGitObjectId(const QString &hash);

private:
    using Completion = GitLaneScheduler::Completion;
    using GitLane = GitLaneScheduler::Lane;

    enum class DiffScope : int { Changes = 0, Commit, Count };
    struct DiffBodyQueue {
        GitDiffStore store;
        QStringList queue;
        QStringList solo;
        QSet<QString> waiting;
        quint64 epoch = 0;
    };
    struct PinnedDiffRequest {
        QString key;
        QString commitHash;
        QString path;
        QString oldPath;
    };

    void refreshDiffStats(bool hasTrackedChanges, bool shouldRefreshDiffBodies);
    static bool diffScopeFromName(const QString &name, DiffScope *scope);
    static QString diffScopeName(DiffScope scope);
    static QString pinnedDiffKey(const QString &commitHash, const QString &path);
    GitItemModel &diffScopeModel(DiffScope scope);
    void resetDiffBodies(DiffScope scope);
    void resetPinnedCommitDiffs();
    void enqueueDiffBodies(DiffScope scope, const QStringList &paths);
    void pumpDiffBodies();
    void startDiffBodyFetch(DiffScope scope, const QStringList &paths);
    void finishDiffBodyFetch(DiffScope scope, const QStringList &paths, quint64 serial,
                             quint64 epoch, bool ok, const QByteArray &out,
                             const QByteArray &err);
    void parseDiffBodies(DiffScope scope, const QStringList &paths, quint64 serial, quint64 epoch,
                         const QByteArray &out);
    void applyDiffBodies(DiffScope scope, const QStringList &paths, const QList<GitDiffFile> &files,
                         const QHash<QString, GitDiffBodyPtr> &diskBodies);
    void failDiffBodies(DiffScope scope, const QStringList &paths, bool tooLarge,
                        const QString &error);
    void startPinnedCommitDiffFetch(const PinnedDiffRequest &request);
    void finishPinnedCommitDiffFetch(const PinnedDiffRequest &request, quint64 serial, quint64 epoch, bool ok,
                                     const QByteArray &out, const QByteArray &err);
    void parsePinnedCommitDiff(const PinnedDiffRequest &request, quint64 serial, quint64 epoch, const QByteArray &out);
    QList<QPair<QString, QString>> diskBodyPaths(DiffScope scope, const QStringList &paths) const;
    void refreshWorktreeDiffBodies();
    void setDiffStats(int additions, int deletions,
                      const QHash<QString, QPair<int, int>> &perFileStats = {});
    void countUntrackedStats(int additions, int deletions,
                             QHash<QString, QPair<int, int>> perFileStats);
    bool runGit(const QStringList &arguments, const QString &operation, Completion completion,
                bool reportBusy = true);
    bool runGitAt(const QString &directory, const QStringList &arguments,
                  const QString &operation, Completion completion, bool reportBusy = true);
    void discoverProject();
    void refreshStatus(bool includeBranches, bool reportBusy = true);
    void refreshBranches(bool reportBusy = true);
    void readWorktrees();
    enum class RefsRead { Branches, Worktrees };
    void settleRefsRead(RefsRead read);
    void startWorktreeProbe();
    void probeNextWorktree();
    void loadHistory(bool reportBusy = true);
    void startHistoryPage(const QString &ref, int skip, const HistoryGraph &graph, bool first, bool reportBusy);
    void applyFirstHistoryPage(QVariantList rows, const HistoryGraph &graph);
    bool historyPrefixOnly(const QVariantList &rows, int oldHeadRow) const;
    void syncSelectionWithHistory(bool reportBusy);
    void resetHistoryPaging();
    void selectCommit(const QString &hash, bool reportBusy);
    void loadSelectedCommitDetails(bool reportBusy = true);
    void finishHistoryParse(span::core::OperationOutcome outcome, bool reportBusy);
    void startPolling();
    void watchWorkTree();
    void noteWorkTreeChanges(const QStringList &relativePaths);
    bool isIgnoredWorkTreePath(const QString &relativePath) const;
    void watchForRepository();
    void setError(const QString &message);
    void clearRepository();
    void configureWatcher();
    void scheduleRefresh(bool includeBranches);
    void flushPendingRefresh();
    void followOnIfUnblocked(bool includeBranches, const std::function<void()> &startNext);
    bool watcherImpliesBranchRefresh(const QString &path) const;
    QString headIdentity() const;
    bool rebuildCommitChanges(const QVariantList &staged, const QVariantList &working);
    bool resolveWorktreePath(const QString &path, QString *absoluteOut, QString *relativeOut = nullptr) const;
    static QString statusName(QChar code);
    static int statusPriority(const QString &status);
    static QString cleanError(const QByteArray &stderrData);
    static QVariantMap changeItem(const QString &path, const QString &oldPath,
                                  const QString &status, bool staged, bool untracked,
                                  bool conflict);

    QString m_projectPath;
    QString m_repositoryRoot;
    QString m_gitDirectory;
    QString m_gitCommonDirectory;
    QString m_currentBranch;
    bool m_headUnborn = false;
    QString m_selectedCommit;
    QVariantMap m_selectedCommitDetails;
    QHash<QString, QVariantMap> m_commitPreviews;
    QString m_selectedParent;
    quint64 m_untrackedStatsRequest = 0;
    quint64 m_historyRequestGeneration = 0;
    bool m_historyLoading = false;
    bool m_historyHasMore = false;
    QString m_historyBaseTip;
    int m_historyBaseOffset = 0;
    HistoryGraph m_historyGraph;
    bool m_historyStale = false;
    QSet<QString> m_historyRefTargets;
    QString m_errorMessage;
    bool m_available = false;
    bool m_idle = false;
    bool m_foreground = true;
    bool m_pendingDiscover = false;
    GitLaneScheduler m_git;
    QFileSystemWatcher m_watcher;
    QFileSystemWatcher m_repositoryAppearWatcher;
    span::platform::DirectoryChangeWatcher m_workTreeWatcher;
    bool m_workTreeDirty = true;
    bool m_workTreeDiffBodiesDirty = false;
    struct UntrackedFileCache;
    QSharedPointer<UntrackedFileCache> untrackedFileCache();
    QSharedPointer<UntrackedFileCache> m_untrackedFiles;
    QTimer m_pollTimer;
    QTimer m_refreshCoalesce;
    bool m_pendingIncludeBranches = false;
    QString m_lastHeadIdentity;
    QHash<QString, QString> m_statuses;
    QSet<QString> m_ignoredPaths;
    quint64 m_statusParseGeneration = 0;
    bool m_statusParsing = false;
    bool m_statusParseReportBusy = false;
    quint64 m_branchesParseGeneration = 0;
    bool m_branchesParseReportBusy = false;
    quint64 m_refsEpoch = 0;
    bool m_refsBranchesPending = false;
    bool m_refsWorktreesPending = false;
    bool m_refsRefreshing = false;
    QVariantMap m_worktreeChanges;
    QStringList m_worktreeProbeQueue;
    quint64 m_worktreeProbeGeneration = 0;
    bool m_worktreeProbePending = false;
    DiffBodyQueue m_diffBodies[int(DiffScope::Count)];
    GitDiffStore m_pinnedCommitDiffs;
    QList<PinnedDiffRequest> m_pinnedCommitDiffQueue;
    QSet<QString> m_pinnedCommitDiffWaiting;
    quint64 m_pinnedCommitDiffEpoch = 0;
    quint64 m_diffBodyRequest = 0;
    bool m_diffBodyInFlight = false;
    int m_diffBodyNextScope = 0;
    GitItemModel m_branches;
    GitItemModel m_worktrees;
    GitItemModel m_history;
    GitItemModel m_commitChanges;
    GitItemModel m_commitDiffFiles;
    int m_diffAdditions = 0;
    int m_diffDeletions = 0;
};
