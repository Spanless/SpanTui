#pragma once

#include "git/git_repository_service.h"

#include <QAbstractListModel>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>

// Not final: qml_types.h derives a QML registration wrapper from default-constructible foreign types.
class GitRefsListModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(GitRepositoryService *repository READ repository WRITE setRepository NOTIFY repositoryChanged FINAL)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged FINAL)
    Q_PROPERTY(bool filtering READ filtering NOTIFY queryChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(bool localExpanded READ localExpanded WRITE setLocalExpanded NOTIFY expansionChanged FINAL)
    Q_PROPERTY(bool otherWorktreeExpanded READ otherWorktreeExpanded WRITE setOtherWorktreeExpanded NOTIFY
                   expansionChanged FINAL)
    Q_PROPERTY(bool remoteExpanded READ remoteExpanded WRITE setRemoteExpanded NOTIFY expansionChanged FINAL)
    Q_PROPERTY(bool tagExpanded READ tagExpanded WRITE setTagExpanded NOTIFY expansionChanged FINAL)
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    Q_PROPERTY(bool hasRows READ hasRows NOTIFY countChanged FINAL)
    Q_PROPERTY(int sectionRowCount READ sectionRowCount NOTIFY layoutCountsChanged FINAL)
    Q_PROPERTY(int sectionGapCount READ sectionGapCount NOTIFY layoutCountsChanged FINAL)
    Q_PROPERTY(int itemRowCount READ itemRowCount NOTIFY layoutCountsChanged FINAL)

public:
    enum Role {
        RowKindRole = Qt::UserRole + 1,
        SectionIdRole,
        TopGapRole,
        ExpandedRole,
        NameRole,
        LeafNameRole,
        GroupNameRole,
        ObjectIdRole,
        CurrentRole,
        UpstreamRole,
        HasUpstreamRole,
        UpstreamGoneRole,
        AheadRole,
        BehindRole,
        HasWorktreeRole,
        WorktreePathRole,
        WorktreeDisplayPathRole,
        WorktreeBranchRole,
        WorktreeHeadRole,
        WorktreeDetachedRole,
        WorktreeBareRole,
        WorktreeMainRole,
        WorktreeCurrentRole,
        WorktreeLockedRole,
        WorktreeLockReasonRole,
        WorktreePrunableRole,
        WorktreeDirtyRole,
        CanOpenWorktreeRole,
    };

    explicit GitRefsListModel(QObject *parent = nullptr);

    GitRepositoryService *repository() const { return m_repository; }
    void setRepository(GitRepositoryService *repository);

    QString query() const { return m_query; }
    void setQuery(const QString &query);
    bool filtering() const { return !m_normalizedQuery.isEmpty(); }

    bool active() const { return m_active; }
    void setActive(bool active);

    bool localExpanded() const { return m_localExpanded; }
    void setLocalExpanded(bool expanded);
    bool otherWorktreeExpanded() const { return m_otherWorktreeExpanded; }
    void setOtherWorktreeExpanded(bool expanded);
    bool remoteExpanded() const { return m_remoteExpanded; }
    void setRemoteExpanded(bool expanded);
    bool tagExpanded() const { return m_tagExpanded; }
    void setTagExpanded(bool expanded);

    int count() const { return int(m_rows.size()); }
    bool hasRows() const { return !m_rows.isEmpty(); }
    int sectionRowCount() const { return m_sectionRowCount; }
    int sectionGapCount() const { return m_sectionGapCount; }
    int itemRowCount() const { return m_itemRowCount; }

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void ensureFresh();
    Q_INVOKABLE void toggleSection(const QString &sectionId);
    Q_INVOKABLE void toggleRemoteGroup(const QString &group);
    Q_INVOKABLE bool isRemoteGroupExpanded(const QString &group) const
    {
        return !m_collapsedRemoteGroups.contains(group);
    }
    Q_INVOKABLE bool shouldPreserveScroll() const { return m_preserveScrollOnReset; }

signals:
    void repositoryChanged();
    void queryChanged();
    void activeChanged();
    void expansionChanged();
    void countChanged();
    void layoutCountsChanged();

private:
    struct Row {
        QString rowKind;
        QString sectionId;
        bool topGap = false;
        bool expanded = false;
        QString name;
        QString leafName;
        QString groupName;
        QString objectId;
        bool current = false;
        QString upstream;
        bool hasUpstream = false;
        bool upstreamGone = false;
        int ahead = 0;
        int behind = 0;
        bool hasWorktree = false;
        QString worktreePath;
        QString worktreeDisplayPath;
        QString worktreeBranch;
        QString worktreeHead;
        bool worktreeDetached = false;
        bool worktreeBare = false;
        bool worktreeMain = false;
        bool worktreeCurrent = false;
        bool worktreeLocked = false;
        QString worktreeLockReason;
        bool worktreePrunable = false;
        bool worktreeDirty = false;
        bool canOpenWorktree = false;

        bool sameIdentity(const Row &other) const
        {
            return rowKind == other.rowKind && sectionId == other.sectionId && groupName == other.groupName
                && name == other.name && worktreePath == other.worktreePath;
        }
        bool operator==(const Row &other) const
        {
            return rowKind == other.rowKind && sectionId == other.sectionId && topGap == other.topGap
                && expanded == other.expanded && name == other.name && leafName == other.leafName
                && groupName == other.groupName && objectId == other.objectId && current == other.current
                && upstream == other.upstream && hasUpstream == other.hasUpstream && upstreamGone == other.upstreamGone
                && ahead == other.ahead && behind == other.behind && hasWorktree == other.hasWorktree
                && worktreePath == other.worktreePath && worktreeDisplayPath == other.worktreeDisplayPath
                && worktreeBranch == other.worktreeBranch && worktreeHead == other.worktreeHead
                && worktreeDetached == other.worktreeDetached && worktreeBare == other.worktreeBare
                && worktreeMain == other.worktreeMain && worktreeCurrent == other.worktreeCurrent
                && worktreeLocked == other.worktreeLocked && worktreeLockReason == other.worktreeLockReason
                && worktreePrunable == other.worktreePrunable && worktreeDirty == other.worktreeDirty
                && canOpenWorktree == other.canOpenWorktree;
        }
    };

    void scheduleRebuild();
    void rebuild(bool preserveScroll);
    void refreshWorktreeDirty();
    void syncCount();

    QPointer<GitRepositoryService> m_repository;
    QTimer m_rebuildTimer;
    QString m_query;
    QString m_normalizedQuery;
    bool m_active = true;
    bool m_dirty = true;
    bool m_localExpanded = true;
    bool m_otherWorktreeExpanded = true;
    bool m_remoteExpanded = true;
    bool m_tagExpanded = true;
    bool m_preserveScrollOnReset = false;
    int m_lastCount = 0;
    int m_sectionRowCount = 0;
    int m_sectionGapCount = 0;
    int m_itemRowCount = 0;

    QSet<QString> m_collapsedRemoteGroups;
    QVector<Row> m_rows;
};
