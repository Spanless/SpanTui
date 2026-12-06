#include "application/git_refs_list_model.h"

#include <QHash>
#include <QStringList>

namespace {

const QString kRowKindSection = QStringLiteral("section");
const QString kRowKindLocal = QStringLiteral("local");
const QString kRowKindWorktree = QStringLiteral("worktree");
const QString kRowKindRemoteGroup = QStringLiteral("remoteGroup");
const QString kRowKindRemote = QStringLiteral("remote");
const QString kRowKindTag = QStringLiteral("tag");

const QString kSectionLocal = QStringLiteral("local");
const QString kSectionWorktrees = QStringLiteral("worktrees");
const QString kSectionRemote = QStringLiteral("remote");
const QString kSectionTags = QStringLiteral("tags");

const QString kFieldKind = QStringLiteral("kind");
const QString kFieldName = QStringLiteral("name");
const QString kFieldGroup = QStringLiteral("group");
const QString kFieldObjectId = QStringLiteral("objectId");
const QString kFieldCommitId = QStringLiteral("commitId");
const QString kFieldCurrent = QStringLiteral("current");
const QString kFieldUpstream = QStringLiteral("upstream");
const QString kFieldHasUpstream = QStringLiteral("hasUpstream");
const QString kFieldUpstreamGone = QStringLiteral("upstreamGone");
const QString kFieldAhead = QStringLiteral("ahead");
const QString kFieldBehind = QStringLiteral("behind");
const QString kFieldPath = QStringLiteral("path");
const QString kFieldDisplayPath = QStringLiteral("displayPath");
const QString kFieldBranch = QStringLiteral("branch");
const QString kFieldHead = QStringLiteral("head");
const QString kFieldHeadId = QStringLiteral("headId");
const QString kFieldDetached = QStringLiteral("detached");
const QString kFieldBare = QStringLiteral("bare");
const QString kFieldMain = QStringLiteral("main");
const QString kFieldLocked = QStringLiteral("locked");
const QString kFieldLockReason = QStringLiteral("lockReason");
const QString kFieldPrunable = QStringLiteral("prunable");

bool matchesQuery(const QString &value, const QString &normalized)
{
    return value.contains(normalized, Qt::CaseInsensitive);
}

QString remoteLeafNameFor(const QString &name, const QString &group)
{
    if (group.isEmpty()) return name;
    const QString prefix = group + QLatin1Char('/');
    return name.startsWith(prefix) ? name.mid(prefix.size()) : name;
}

} // namespace

GitRefsListModel::GitRefsListModel(QObject *parent) : QAbstractListModel(parent)
{
    m_rebuildTimer.setSingleShot(true);
    m_rebuildTimer.setInterval(0);
    connect(&m_rebuildTimer, &QTimer::timeout, this, [this]() {
        if (m_active && m_dirty) rebuild(true);
    });
}

void GitRefsListModel::setRepository(GitRepositoryService *repository)
{
    if (m_repository == repository) return;
    if (m_repository) {
        disconnect(m_repository, nullptr, this, nullptr);
        if (m_repository->branches()) disconnect(m_repository->branches(), nullptr, this, nullptr);
        if (m_repository->worktrees()) disconnect(m_repository->worktrees(), nullptr, this, nullptr);
    }
    m_repository = repository;
    m_collapsedRemoteGroups.clear();
    if (m_repository) {
        const auto connectItemModel = [this](GitItemModel *model) {
            if (!model) return;
            connect(model, &QAbstractItemModel::dataChanged, this, &GitRefsListModel::scheduleRebuild);
            connect(model, &QAbstractItemModel::modelReset, this, &GitRefsListModel::scheduleRebuild);
            connect(model, &QAbstractItemModel::rowsInserted, this, &GitRefsListModel::scheduleRebuild);
            connect(model, &QAbstractItemModel::rowsRemoved, this, &GitRefsListModel::scheduleRebuild);
        };
        connectItemModel(m_repository->branches());
        connectItemModel(m_repository->worktrees());
        connect(m_repository, &GitRepositoryService::worktreeChangesChanged, this,
                &GitRefsListModel::refreshWorktreeDirty);
    }
    emit repositoryChanged();
    scheduleRebuild();
}

void GitRefsListModel::setQuery(const QString &query)
{
    if (m_query == query) return;
    m_query = query;
    const QString normalized = query.trimmed();
    const bool filterChanged = normalized.compare(m_normalizedQuery, Qt::CaseInsensitive) != 0;
    m_normalizedQuery = normalized;
    emit queryChanged();
    if (!filterChanged) return;
    if (m_active)
        rebuild(false);
    else
        m_dirty = true;
}

void GitRefsListModel::setActive(bool active)
{
    if (m_active == active) return;
    m_active = active;
    emit activeChanged();
    if (m_active && m_dirty) rebuild(false);
}

void GitRefsListModel::setLocalExpanded(bool expanded)
{
    if (m_localExpanded == expanded) return;
    m_localExpanded = expanded;
    emit expansionChanged();
    if (m_active)
        rebuild(true);
    else
        m_dirty = true;
}

void GitRefsListModel::setOtherWorktreeExpanded(bool expanded)
{
    if (m_otherWorktreeExpanded == expanded) return;
    m_otherWorktreeExpanded = expanded;
    emit expansionChanged();
    if (m_active)
        rebuild(true);
    else
        m_dirty = true;
}

void GitRefsListModel::setRemoteExpanded(bool expanded)
{
    if (m_remoteExpanded == expanded) return;
    m_remoteExpanded = expanded;
    emit expansionChanged();
    if (m_active)
        rebuild(true);
    else
        m_dirty = true;
}

void GitRefsListModel::setTagExpanded(bool expanded)
{
    if (m_tagExpanded == expanded) return;
    m_tagExpanded = expanded;
    emit expansionChanged();
    if (m_active)
        rebuild(true);
    else
        m_dirty = true;
}

int GitRefsListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant GitRefsListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) return {};
    const Row &row = m_rows.at(index.row());
    switch (role) {
    case RowKindRole: return row.rowKind;
    case SectionIdRole: return row.sectionId;
    case TopGapRole: return row.topGap;
    case ExpandedRole: return row.expanded;
    case NameRole: return row.name;
    case LeafNameRole: return row.leafName;
    case GroupNameRole: return row.groupName;
    case ObjectIdRole: return row.objectId;
    case CurrentRole: return row.current;
    case UpstreamRole: return row.upstream;
    case HasUpstreamRole: return row.hasUpstream;
    case UpstreamGoneRole: return row.upstreamGone;
    case AheadRole: return row.ahead;
    case BehindRole: return row.behind;
    case HasWorktreeRole: return row.hasWorktree;
    case WorktreePathRole: return row.worktreePath;
    case WorktreeDisplayPathRole: return row.worktreeDisplayPath;
    case WorktreeBranchRole: return row.worktreeBranch;
    case WorktreeHeadRole: return row.worktreeHead;
    case WorktreeDetachedRole: return row.worktreeDetached;
    case WorktreeBareRole: return row.worktreeBare;
    case WorktreeMainRole: return row.worktreeMain;
    case WorktreeCurrentRole: return row.worktreeCurrent;
    case WorktreeLockedRole: return row.worktreeLocked;
    case WorktreeLockReasonRole: return row.worktreeLockReason;
    case WorktreePrunableRole: return row.worktreePrunable;
    case WorktreeDirtyRole: return row.worktreeDirty;
    case CanOpenWorktreeRole: return row.canOpenWorktree;
    default: return {};
    }
}

QHash<int, QByteArray> GitRefsListModel::roleNames() const
{
    return {
        {RowKindRole, QByteArrayLiteral("rowKind")},
        {SectionIdRole, QByteArrayLiteral("sectionId")},
        {TopGapRole, QByteArrayLiteral("topGap")},
        {ExpandedRole, QByteArrayLiteral("expanded")},
        {NameRole, QByteArrayLiteral("name")},
        {LeafNameRole, QByteArrayLiteral("leafName")},
        {GroupNameRole, QByteArrayLiteral("groupName")},
        {ObjectIdRole, QByteArrayLiteral("objectId")},
        {CurrentRole, QByteArrayLiteral("current")},
        {UpstreamRole, QByteArrayLiteral("upstream")},
        {HasUpstreamRole, QByteArrayLiteral("hasUpstream")},
        {UpstreamGoneRole, QByteArrayLiteral("upstreamGone")},
        {AheadRole, QByteArrayLiteral("ahead")},
        {BehindRole, QByteArrayLiteral("behind")},
        {HasWorktreeRole, QByteArrayLiteral("hasWorktree")},
        {WorktreePathRole, QByteArrayLiteral("worktreePath")},
        {WorktreeDisplayPathRole, QByteArrayLiteral("worktreeDisplayPath")},
        {WorktreeBranchRole, QByteArrayLiteral("worktreeBranch")},
        {WorktreeHeadRole, QByteArrayLiteral("worktreeHead")},
        {WorktreeDetachedRole, QByteArrayLiteral("worktreeDetached")},
        {WorktreeBareRole, QByteArrayLiteral("worktreeBare")},
        {WorktreeMainRole, QByteArrayLiteral("worktreeMain")},
        {WorktreeCurrentRole, QByteArrayLiteral("worktreeCurrent")},
        {WorktreeLockedRole, QByteArrayLiteral("worktreeLocked")},
        {WorktreeLockReasonRole, QByteArrayLiteral("worktreeLockReason")},
        {WorktreePrunableRole, QByteArrayLiteral("worktreePrunable")},
        {WorktreeDirtyRole, QByteArrayLiteral("worktreeDirty")},
        {CanOpenWorktreeRole, QByteArrayLiteral("canOpenWorktree")},
    };
}

void GitRefsListModel::ensureFresh()
{
    if (!m_dirty) return;
    m_rebuildTimer.stop();
    rebuild(false);
}

void GitRefsListModel::toggleSection(const QString &sectionId)
{
    if (sectionId == kSectionLocal)
        setLocalExpanded(!m_localExpanded);
    else if (sectionId == kSectionWorktrees)
        setOtherWorktreeExpanded(!m_otherWorktreeExpanded);
    else if (sectionId == kSectionRemote)
        setRemoteExpanded(!m_remoteExpanded);
    else if (sectionId == kSectionTags)
        setTagExpanded(!m_tagExpanded);
}

void GitRefsListModel::toggleRemoteGroup(const QString &group)
{
    if (group.isEmpty()) return;
    if (m_collapsedRemoteGroups.contains(group))
        m_collapsedRemoteGroups.remove(group);
    else
        m_collapsedRemoteGroups.insert(group);
    emit expansionChanged();
    if (m_active)
        rebuild(true);
    else
        m_dirty = true;
}

void GitRefsListModel::scheduleRebuild()
{
    m_dirty = true;
    if (!m_active) return;
    if (!m_rebuildTimer.isActive()) m_rebuildTimer.start();
}

void GitRefsListModel::refreshWorktreeDirty()
{
    if (!m_repository || m_rows.isEmpty()) return;
    const QVariantMap changes = m_repository->worktreeChanges();
    int rangeStart = -1;
    for (int i = 0; i < m_rows.size(); ++i) {
        Row &row = m_rows[i];
        if (!row.hasWorktree && row.rowKind != kRowKindWorktree) {
            if (rangeStart >= 0) {
                emit dataChanged(index(rangeStart, 0), index(i - 1, 0), {WorktreeDirtyRole});
                rangeStart = -1;
            }
            continue;
        }
        const bool dirty = changes.value(row.worktreePath).toBool();
        if (row.worktreeDirty != dirty) {
            row.worktreeDirty = dirty;
            if (rangeStart < 0) rangeStart = i;
        } else if (rangeStart >= 0) {
            emit dataChanged(index(rangeStart, 0), index(i - 1, 0), {WorktreeDirtyRole});
            rangeStart = -1;
        }
    }
    if (rangeStart >= 0) {
        emit dataChanged(index(rangeStart, 0), index(int(m_rows.size()) - 1, 0), {WorktreeDirtyRole});
    }
}

void GitRefsListModel::rebuild(bool preserveScroll)
{
    m_rebuildTimer.stop();
    m_dirty = false;

    const bool isFiltering = !m_normalizedQuery.isEmpty();
    const QVariantMap worktreeChanges = m_repository ? m_repository->worktreeChanges() : QVariantMap{};

    QVector<QVariantMap> allTrees;
    QHash<QString, QVariantMap> treeByBranch;
    if (m_repository && m_repository->worktrees()) {
        const QVariantList &wtItems = m_repository->worktrees()->items();
        if (wtItems.size() >= 2) {
            allTrees.reserve(wtItems.size());
            for (const QVariant &value : wtItems) {
                const QVariantMap tree = value.toMap();
                if (tree.isEmpty()) continue;
                allTrees.push_back(tree);
                const QString branch = tree.value(kFieldBranch).toString();
                if (!tree.value(kFieldBare).toBool() && !tree.value(kFieldDetached).toBool() && !branch.isEmpty()) {
                    treeByBranch.insert(branch, tree);
                }
            }
        }
    }

    QSet<QString> localNames;
    struct LocalEntry {
        QVariantMap item;
        QVariantMap tree;
        bool hasTree = false;
    };
    QVector<LocalEntry> localList;
    QStringList remoteGroups;
    QHash<QString, QVector<QVariantMap>> remoteByGroup;
    QVector<QVariantMap> tagList;

    if (m_repository && m_repository->branches()) {
        const QVariantList &branchItems = m_repository->branches()->items();
        for (const QVariant &value : branchItems) {
            const QVariantMap item = value.toMap();
            if (item.isEmpty()) continue;
            const QString kind = item.value(kFieldKind).toString();
            const QString name = item.value(kFieldName).toString();
            if (kind == kRowKindLocal) {
                localNames.insert(name);
                const auto treeIt = treeByBranch.constFind(name);
                const bool hasTree = (treeIt != treeByBranch.cend());
                if (!isFiltering || matchesQuery(name, m_normalizedQuery)
                    || (hasTree
                        && (matchesQuery(treeIt->value(kFieldName).toString(), m_normalizedQuery)
                            || matchesQuery(treeIt->value(kFieldDisplayPath).toString(), m_normalizedQuery)))) {
                    localList.push_back(LocalEntry{item, hasTree ? *treeIt : QVariantMap{}, hasTree});
                }
            } else if (kind == kRowKindRemote) {
                if (!isFiltering || matchesQuery(name, m_normalizedQuery)) {
                    const QString group = item.value(kFieldGroup).toString();
                    if (!remoteByGroup.contains(group)) remoteGroups.push_back(group);
                    remoteByGroup[group].push_back(item);
                }
            } else if (kind == kRowKindTag) {
                if (!isFiltering || matchesQuery(name, m_normalizedQuery)) tagList.push_back(item);
            }
        }
    }

    QVector<QVariantMap> otherWorktrees;
    for (const QVariantMap &tree : allTrees) {
        const QString branch = tree.value(kFieldBranch).toString();
        const bool onLocalBranch = !tree.value(kFieldBare).toBool() && !tree.value(kFieldDetached).toBool()
            && !branch.isEmpty() && localNames.contains(branch);
        if (!onLocalBranch
            && (!isFiltering || matchesQuery(tree.value(kFieldName).toString(), m_normalizedQuery)
                || matchesQuery(branch, m_normalizedQuery)
                || matchesQuery(tree.value(kFieldDisplayPath).toString(), m_normalizedQuery))) {
            otherWorktrees.push_back(tree);
        }
    }

    const auto fillWorktreeFields = [&worktreeChanges](Row &row, const QVariantMap &tree) {
        row.worktreePath = tree.value(kFieldPath).toString();
        row.worktreeDisplayPath = tree.value(kFieldDisplayPath).toString();
        row.worktreeBranch = tree.value(kFieldBranch).toString();
        row.worktreeHead = tree.value(kFieldHead).toString();
        row.worktreeDetached = tree.value(kFieldDetached).toBool();
        row.worktreeBare = tree.value(kFieldBare).toBool();
        row.worktreeMain = tree.value(kFieldMain).toBool();
        row.worktreeCurrent = tree.value(kFieldCurrent).toBool();
        row.worktreeLocked = tree.value(kFieldLocked).toBool();
        row.worktreeLockReason = tree.value(kFieldLockReason).toString();
        row.worktreePrunable = tree.value(kFieldPrunable).toBool();
        row.worktreeDirty = worktreeChanges.value(row.worktreePath).toBool();
        row.canOpenWorktree = !row.worktreeBare && !row.worktreePrunable && !row.worktreePath.isEmpty();
    };

    QVector<Row> nextRows;
    int sections = 0;
    int gaps = 0;
    int items = 0;

    if (!localList.isEmpty()) {
        Row header;
        header.rowKind = kRowKindSection;
        header.sectionId = kSectionLocal;
        header.topGap = false;
        header.expanded = m_localExpanded || isFiltering;
        nextRows.push_back(std::move(header));
        ++sections;
        if (m_localExpanded || isFiltering) {
            for (const LocalEntry &entry : localList) {
                Row row;
                row.rowKind = kRowKindLocal;
                row.name = entry.item.value(kFieldName).toString();
                row.objectId = entry.item.value(kFieldObjectId).toString();
                row.current = entry.item.value(kFieldCurrent).toBool();
                row.upstream = entry.item.value(kFieldUpstream).toString();
                row.hasUpstream = entry.item.value(kFieldHasUpstream).toBool();
                row.upstreamGone = entry.item.value(kFieldUpstreamGone).toBool();
                row.ahead = entry.item.value(kFieldAhead).toInt();
                row.behind = entry.item.value(kFieldBehind).toInt();
                row.hasWorktree = entry.hasTree;
                if (entry.hasTree) fillWorktreeFields(row, entry.tree);
                nextRows.push_back(std::move(row));
                ++items;
            }
        }
    }

    if (!otherWorktrees.isEmpty()) {
        const bool hasPrev = sections > 0;
        Row header;
        header.rowKind = kRowKindSection;
        header.sectionId = kSectionWorktrees;
        header.topGap = hasPrev;
        header.expanded = m_otherWorktreeExpanded || isFiltering;
        nextRows.push_back(std::move(header));
        ++sections;
        if (hasPrev) ++gaps;
        if (m_otherWorktreeExpanded || isFiltering) {
            for (const QVariantMap &tree : otherWorktrees) {
                Row row;
                row.rowKind = kRowKindWorktree;
                const QString treeName = tree.value(kFieldName).toString();
                const QString displayPath = tree.value(kFieldDisplayPath).toString();
                row.name = treeName.isEmpty() ? displayPath : treeName;
                row.objectId = tree.value(kFieldHeadId).toString();
                row.current = tree.value(kFieldCurrent).toBool();
                row.hasWorktree = true;
                fillWorktreeFields(row, tree);
                nextRows.push_back(std::move(row));
                ++items;
            }
        }
    }

    if (!remoteGroups.isEmpty()) {
        const bool hasPrev = sections > 0;
        Row header;
        header.rowKind = kRowKindSection;
        header.sectionId = kSectionRemote;
        header.topGap = hasPrev;
        header.expanded = m_remoteExpanded || isFiltering;
        nextRows.push_back(std::move(header));
        ++sections;
        if (hasPrev) ++gaps;
        if (m_remoteExpanded || isFiltering) {
            for (const QString &group : remoteGroups) {
                const bool groupOpen = isFiltering || isRemoteGroupExpanded(group);
                Row groupRow;
                groupRow.rowKind = kRowKindRemoteGroup;
                groupRow.groupName = group;
                groupRow.expanded = groupOpen;
                nextRows.push_back(std::move(groupRow));
                ++items;
                if (groupOpen) {
                    const QVector<QVariantMap> groupItems = remoteByGroup.value(group);
                    for (const QVariantMap &item : groupItems) {
                        Row row;
                        row.rowKind = kRowKindRemote;
                        row.name = item.value(kFieldName).toString();
                        row.groupName = item.value(kFieldGroup).toString();
                        row.leafName = remoteLeafNameFor(row.name, row.groupName);
                        row.objectId = item.value(kFieldObjectId).toString();
                        nextRows.push_back(std::move(row));
                        ++items;
                    }
                }
            }
        }
    }

    if (!tagList.isEmpty()) {
        const bool hasPrev = sections > 0;
        Row header;
        header.rowKind = kRowKindSection;
        header.sectionId = kSectionTags;
        header.topGap = hasPrev;
        header.expanded = m_tagExpanded || isFiltering;
        nextRows.push_back(std::move(header));
        ++sections;
        if (hasPrev) ++gaps;
        if (m_tagExpanded || isFiltering) {
            for (const QVariantMap &item : tagList) {
                Row row;
                row.rowKind = kRowKindTag;
                row.name = item.value(kFieldName).toString();
                const QString commitId = item.value(kFieldCommitId).toString();
                row.objectId = commitId.isEmpty() ? item.value(kFieldObjectId).toString() : commitId;
                nextRows.push_back(std::move(row));
                ++items;
            }
        }
    }

    bool sameLayout = (m_rows.size() == nextRows.size());
    for (int i = 0; sameLayout && i < m_rows.size(); ++i) {
        if (!m_rows.at(i).sameIdentity(nextRows.at(i))) sameLayout = false;
    }

    const bool countsChanged = (m_sectionRowCount != sections || m_sectionGapCount != gaps || m_itemRowCount != items);
    m_sectionRowCount = sections;
    m_sectionGapCount = gaps;
    m_itemRowCount = items;

    if (sameLayout) {
        int rangeStart = -1;
        for (int i = 0; i < m_rows.size(); ++i) {
            if (!(m_rows.at(i) == nextRows.at(i))) {
                m_rows[i] = nextRows.at(i);
                if (rangeStart < 0) rangeStart = i;
            } else if (rangeStart >= 0) {
                emit dataChanged(index(rangeStart, 0), index(i - 1, 0));
                rangeStart = -1;
            }
        }
        if (rangeStart >= 0) {
            emit dataChanged(index(rangeStart, 0), index(int(m_rows.size()) - 1, 0));
        }
    } else {
        m_preserveScrollOnReset = preserveScroll;
        beginResetModel();
        m_rows = std::move(nextRows);
        endResetModel();
        m_preserveScrollOnReset = false;
        syncCount();
    }

    if (countsChanged) emit layoutCountsChanged();
}

void GitRefsListModel::syncCount()
{
    const int current = int(m_rows.size());
    if (current == m_lastCount) return;
    m_lastCount = current;
    emit countChanged();
}
