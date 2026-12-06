#include "application/git_commit_diff_row_model.h"

#include <QMap>

#include <algorithm>

namespace {

const QString kFieldPath = QStringLiteral("path");
const QString kFieldOldPath = QStringLiteral("oldPath");
const QString kFieldStatus = QStringLiteral("status");
const QString kFieldAdditions = QStringLiteral("additions");
const QString kFieldDeletions = QStringLiteral("deletions");
const QString kFieldBinary = QStringLiteral("binary");
const QString kDefaultStatus = QStringLiteral("modified");

int decimalDigits(int value)
{
    if (value <= 0) return 0;
    int digits = 0;
    while (value > 0) {
        value /= 10;
        ++digits;
    }
    return digits;
}

void measureStatWidth(int additions, int deletions, int *singleChars, int *pairChars)
{
    const int plus = additions > 0 ? decimalDigits(additions) + 1 : 0;
    const int minus = deletions > 0 ? decimalDigits(deletions) + 1 : 0;
    if (plus > 0 && minus > 0)
        *pairChars = std::max(*pairChars, plus + minus);
    else
        *singleChars = std::max(*singleChars, plus + minus);
}

} // namespace

GitCommitDiffRowModel::GitCommitDiffRowModel(QObject *parent) : QAbstractListModel(parent)
{
    m_rebuildTimer.setSingleShot(true);
    m_rebuildTimer.setInterval(0);
    connect(&m_rebuildTimer, &QTimer::timeout, this, [this]() {
        if (m_active && m_dirty) rebuild();
    });
}

void GitCommitDiffRowModel::setSourceModel(GitItemModel *model)
{
    if (m_sourceModel == model) return;
    if (m_sourceModel) disconnect(m_sourceModel, nullptr, this, nullptr);
    m_sourceModel = model;
    if (m_sourceModel) {
        connect(m_sourceModel, &QAbstractItemModel::modelReset, this, &GitCommitDiffRowModel::resetStateAndRebuild);
        connect(m_sourceModel, &QAbstractItemModel::rowsInserted, this, &GitCommitDiffRowModel::scheduleRebuild);
        connect(m_sourceModel, &QAbstractItemModel::rowsRemoved, this, [this]() {
            if (m_sourceModel && m_sourceModel->count() == 0) clearViewState();
            scheduleRebuild();
        });
        connect(m_sourceModel, &QAbstractItemModel::dataChanged, this, &GitCommitDiffRowModel::scheduleRebuild);
    }
    emit sourceModelChanged();
    resetStateAndRebuild();
}

void GitCommitDiffRowModel::setGrouped(bool grouped)
{
    if (m_grouped == grouped) return;
    m_grouped = grouped;
    emit groupedChanged();
    m_dirty = true;
    if (m_active) rebuild();
}

void GitCommitDiffRowModel::setActive(bool active)
{
    if (m_active == active) return;
    m_active = active;
    emit activeChanged();
    if (m_active && m_dirty) rebuild();
}

int GitCommitDiffRowModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant GitCommitDiffRowModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= int(m_rows.size())) return {};
    const Row &row = m_rows.at(size_t(index.row()));
    switch (role) {
    case IsHeaderRole: return row.isHeader;
    case DirPathRole: return row.dirPath;
    case FilePathRole: return row.filePath;
    case OldPathRole: return row.oldPath;
    case GitStatusRole: return row.gitStatus;
    case AdditionsRole: return row.additions;
    case DeletionsRole: return row.deletions;
    case BinaryRole: return row.binary;
    case DirOpenRole: return row.dirOpen;
    case ExpandedRole: return row.expanded;
    default: return {};
    }
}

QHash<int, QByteArray> GitCommitDiffRowModel::roleNames() const
{
    return {
        {IsHeaderRole, QByteArrayLiteral("isHeader")},   {DirPathRole, QByteArrayLiteral("dirPath")},
        {FilePathRole, QByteArrayLiteral("filePath")},   {OldPathRole, QByteArrayLiteral("oldPath")},
        {GitStatusRole, QByteArrayLiteral("gitStatus")}, {AdditionsRole, QByteArrayLiteral("additions")},
        {DeletionsRole, QByteArrayLiteral("deletions")}, {BinaryRole, QByteArrayLiteral("binary")},
        {DirOpenRole, QByteArrayLiteral("dirOpen")},     {ExpandedRole, QByteArrayLiteral("expanded")},
    };
}

void GitCommitDiffRowModel::togglePath(const QString &path)
{
    if (path.isEmpty()) return;
    if (m_dirty) rebuild();
    const bool wasAny = !m_expandedPaths.isEmpty();
    const bool nowExpanded = !m_expandedPaths.contains(path);
    if (nowExpanded)
        m_expandedPaths.insert(path);
    else
        m_expandedPaths.remove(path);

    for (int i = 0; i < int(m_rows.size()); ++i) {
        Row &row = m_rows[size_t(i)];
        if (!row.isHeader && row.filePath == path) {
            row.expanded = nowExpanded;
            emit dataChanged(index(i, 0), index(i, 0), {ExpandedRole});
            break;
        }
    }
    if (wasAny != !m_expandedPaths.isEmpty()) emit expansionChanged();
}

void GitCommitDiffRowModel::toggleDir(const QString &dir)
{
    if (!m_grouped) return;
    if (m_dirty) rebuild();

    int headerRow = -1;
    for (int i = 0; i < int(m_rows.size()); ++i) {
        if (m_rows.at(size_t(i)).isHeader && m_rows.at(size_t(i)).dirPath == dir) {
            headerRow = i;
            break;
        }
    }
    if (headerRow < 0) return;

    if (m_collapsedDirs.contains(dir)) {
        m_collapsedDirs.remove(dir);
        m_rows[size_t(headerRow)].dirOpen = true;
        emit dataChanged(index(headerRow, 0), index(headerRow, 0), {DirOpenRole});
        std::vector<Row> files = m_groupedFiles.value(dir);
        for (Row &file : files) {
            file.dirOpen = true;
            file.expanded = m_expandedPaths.contains(file.filePath);
        }
        if (!files.empty()) {
            const int first = headerRow + 1;
            const int last = headerRow + int(files.size());
            beginInsertRows({}, first, last);
            m_rows.insert(m_rows.begin() + first, files.cbegin(), files.cend());
            endInsertRows();
            syncCount();
        }
    } else {
        m_collapsedDirs.insert(dir);
        m_rows[size_t(headerRow)].dirOpen = false;
        emit dataChanged(index(headerRow, 0), index(headerRow, 0), {DirOpenRole});
        int childCount = 0;
        while (headerRow + 1 + childCount < int(m_rows.size())) {
            const Row &candidate = m_rows.at(size_t(headerRow + 1 + childCount));
            if (candidate.isHeader || candidate.dirPath != dir) break;
            ++childCount;
        }
        if (childCount > 0) {
            const int first = headerRow + 1;
            const int last = headerRow + childCount;
            beginRemoveRows({}, first, last);
            m_rows.erase(m_rows.begin() + first, m_rows.begin() + last + 1);
            endRemoveRows();
            syncCount();
        }
    }
}

void GitCommitDiffRowModel::setAllExpanded(bool expanded)
{
    if (m_dirty) rebuild();
    const bool wasAny = !m_expandedPaths.isEmpty();
    if (expanded) {
        if (m_expandedPaths == m_allFilePaths && m_collapsedDirs.isEmpty()) return;
        m_expandedPaths = m_allFilePaths;
        m_collapsedDirs.clear();
    } else {
        if (m_expandedPaths.isEmpty()) return;
        m_expandedPaths.clear();
    }
    rebuild();
    if (wasAny != !m_expandedPaths.isEmpty()) emit expansionChanged();
}

void GitCommitDiffRowModel::ensureFresh()
{
    if (!m_dirty) return;
    m_rebuildTimer.stop();
    rebuild();
}

void GitCommitDiffRowModel::clearViewState()
{
    const bool wasAny = !m_expandedPaths.isEmpty();
    m_expandedPaths.clear();
    m_collapsedDirs.clear();
    if (wasAny) emit expansionChanged();
}

void GitCommitDiffRowModel::scheduleRebuild()
{
    m_dirty = true;
    if (!m_active) return;
    if (!m_rebuildTimer.isActive()) m_rebuildTimer.start();
}

void GitCommitDiffRowModel::resetStateAndRebuild()
{
    clearViewState();
    m_dirty = true;
    m_rebuildTimer.stop();
    if (m_active) rebuild();
}

void GitCommitDiffRowModel::rebuild()
{
    m_rebuildTimer.stop();
    m_dirty = false;

    std::vector<Row> entries;
    QMap<QString, QPair<int, int>> groupStats;
    QSet<QString> nextPaths;
    int totalAdds = 0;
    int totalDels = 0;
    int singleChars = 0;
    int pairChars = 0;

    if (m_sourceModel) {
        const QVariantList &items = m_sourceModel->items();
        entries.reserve(size_t(items.size()));
        nextPaths.reserve(items.size());
        for (const QVariant &value : items) {
            const QVariantMap item = value.toMap();
            const QString path = item.value(kFieldPath).toString();
            if (path.isEmpty()) continue;
            const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
            const QString dir = slash > 0 ? path.left(slash) : QString();
            const QString status = item.value(kFieldStatus).toString();
            const int adds = item.value(kFieldAdditions).toInt();
            const int dels = item.value(kFieldDeletions).toInt();
            Row entry;
            entry.isHeader = false;
            entry.dirPath = dir;
            entry.filePath = path;
            entry.oldPath = item.value(kFieldOldPath).toString();
            entry.gitStatus = status.isEmpty() ? kDefaultStatus : status;
            entry.additions = adds;
            entry.deletions = dels;
            entry.binary = item.value(kFieldBinary).toBool();
            entries.push_back(std::move(entry));
            nextPaths.insert(path);

            measureStatWidth(adds, dels, &singleChars, &pairChars);
            auto &group = groupStats[dir];
            group.first += adds;
            group.second += dels;
            totalAdds += adds;
            totalDels += dels;
        }
    }

    if (m_grouped) {
        std::sort(entries.begin(), entries.end(), [](const Row &a, const Row &b) {
            if (a.dirPath != b.dirPath) return a.dirPath < b.dirPath;
            return a.filePath < b.filePath;
        });
        for (auto it = groupStats.cbegin(); it != groupStats.cend(); ++it) {
            measureStatWidth(it.value().first, it.value().second, &singleChars, &pairChars);
        }
    }

    const bool wasAny = !m_expandedPaths.isEmpty();
    m_expandedPaths.intersect(nextPaths);
    for (auto it = m_collapsedDirs.begin(); it != m_collapsedDirs.end();) {
        if (!groupStats.contains(*it))
            it = m_collapsedDirs.erase(it);
        else
            ++it;
    }
    m_allFilePaths = std::move(nextPaths);
    const int nextFileCount = int(entries.size());

    std::vector<Row> nextRows;
    QHash<QString, std::vector<Row>> nextGroupedFiles;
    if (m_grouped) {
        nextRows.reserve(entries.size() + size_t(groupStats.size()));
        bool hasCurrentDir = false;
        QString currentDir;
        for (Row &entry : entries) {
            const bool dirOpen = !m_collapsedDirs.contains(entry.dirPath);
            entry.dirOpen = dirOpen;
            entry.expanded = m_expandedPaths.contains(entry.filePath);
            if (!hasCurrentDir || entry.dirPath != currentDir) {
                hasCurrentDir = true;
                currentDir = entry.dirPath;
                const auto stats = groupStats.value(currentDir);
                Row header;
                header.isHeader = true;
                header.dirPath = currentDir;
                header.gitStatus = kDefaultStatus;
                header.additions = stats.first;
                header.deletions = stats.second;
                header.dirOpen = dirOpen;
                nextRows.push_back(std::move(header));
            }
            nextGroupedFiles[entry.dirPath].push_back(entry);
            if (dirOpen) {
                nextRows.push_back(entry);
            }
        }
    } else {
        for (Row &entry : entries) {
            entry.dirOpen = true;
            entry.expanded = m_expandedPaths.contains(entry.filePath);
        }
        nextRows = std::move(entries);
    }

    m_groupedFiles = std::move(nextGroupedFiles);

    bool sameLayout = (m_rows.size() == nextRows.size());
    for (size_t i = 0; sameLayout && i < m_rows.size(); ++i) {
        if (!m_rows.at(i).sameIdentity(nextRows.at(i))) sameLayout = false;
    }

    if (sameLayout) {
        int rangeStart = -1;
        bool dataFieldsChanged = false;
        bool dirOpenChanged = false;
        bool expandedChanged = false;
        const auto flushRange = [&](int rangeEnd) {
            QList<int> roles;
            if (!dataFieldsChanged) {
                if (dirOpenChanged) roles.push_back(DirOpenRole);
                if (expandedChanged) roles.push_back(ExpandedRole);
            }
            emit dataChanged(index(rangeStart, 0), index(rangeEnd, 0), roles);
            rangeStart = -1;
            dataFieldsChanged = false;
            dirOpenChanged = false;
            expandedChanged = false;
        };
        for (int i = 0; i < int(m_rows.size()); ++i) {
            const Row &oldRow = m_rows.at(size_t(i));
            const Row &newRow = nextRows.at(size_t(i));
            if (!(oldRow == newRow)) {
                if (oldRow.oldPath != newRow.oldPath || oldRow.gitStatus != newRow.gitStatus
                    || oldRow.additions != newRow.additions || oldRow.deletions != newRow.deletions
                    || oldRow.binary != newRow.binary) {
                    dataFieldsChanged = true;
                }
                if (oldRow.dirOpen != newRow.dirOpen) dirOpenChanged = true;
                if (oldRow.expanded != newRow.expanded) expandedChanged = true;
                m_rows[size_t(i)] = newRow;
                if (rangeStart < 0) rangeStart = i;
            } else if (rangeStart >= 0) {
                flushRange(i - 1);
            }
        }
        if (rangeStart >= 0) {
            flushRange(int(m_rows.size()) - 1);
        }
    } else {
        beginResetModel();
        m_rows = std::move(nextRows);
        endResetModel();
        syncCount();
    }

    if (m_fileCount != nextFileCount || m_totalAdditions != totalAdds || m_totalDeletions != totalDels
        || m_statSingleChars != singleChars || m_statPairChars != pairChars) {
        m_fileCount = nextFileCount;
        m_totalAdditions = totalAdds;
        m_totalDeletions = totalDels;
        m_statSingleChars = singleChars;
        m_statPairChars = pairChars;
        emit summaryChanged();
    }
    if (wasAny != !m_expandedPaths.isEmpty()) emit expansionChanged();
}

void GitCommitDiffRowModel::syncCount()
{
    const int current = int(m_rows.size());
    if (current == m_lastCount) return;
    m_lastCount = current;
    emit countChanged();
}
