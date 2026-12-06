#include "application/git_history_filter_model.h"

#include <QVariantList>

namespace {

const QString kFieldSubject = QStringLiteral("subject");
const QString kFieldShortHash = QStringLiteral("shortHash");
const QString kFieldHash = QStringLiteral("hash");
const QString kFieldAuthor = QStringLiteral("author");
const QString kFieldRefs = QStringLiteral("refs");
const QString kFieldDecorations = QStringLiteral("decorations");
const QString kFieldLabel = QStringLiteral("label");

} // namespace

GitHistoryFilterModel::GitHistoryFilterModel(QObject *parent) : QSortFilterProxyModel(parent)
{
    setDynamicSortFilter(true);
    connect(this, &QAbstractItemModel::rowsInserted, this, &GitHistoryFilterModel::syncCount);
    connect(this, &QAbstractItemModel::rowsRemoved, this, &GitHistoryFilterModel::syncCount);
    connect(this, &QAbstractItemModel::modelReset, this, &GitHistoryFilterModel::syncCount);
    connect(this, &QAbstractItemModel::layoutChanged, this, &GitHistoryFilterModel::syncCount);
}

void GitHistoryFilterModel::setSourceHistory(GitItemModel *model)
{
    if (m_sourceHistory == model) return;
    m_sourceHistory = model;
    setSourceModel(model);
    emit sourceHistoryChanged();
    syncCount();
}

void GitHistoryFilterModel::setQuery(const QString &query)
{
    if (m_query == query) return;
    m_query = query;
    const QString normalized = query.trimmed();
    if (normalized.compare(m_normalizedQuery, Qt::CaseInsensitive) != 0) {
        beginFilterChange();
        m_normalizedQuery = normalized;
        endFilterChange(Direction::Rows);
        syncCount();
    } else {
        m_normalizedQuery = normalized;
    }
    emit queryChanged();
}

QHash<int, QByteArray> GitHistoryFilterModel::roleNames() const
{
    return {{GitItemModel::ItemRole, QByteArrayLiteral("item")}};
}

QVariantMap GitHistoryFilterModel::itemAt(int proxyRow) const
{
    const int sourceRow = sourceRowForProxyRow(proxyRow);
    return (m_sourceHistory && sourceRow >= 0) ? m_sourceHistory->itemAt(sourceRow) : QVariantMap{};
}

int GitHistoryFilterModel::rowOfHash(const QString &hash) const
{
    const int sourceRow = sourceRowOfHash(hash);
    return sourceRow >= 0 ? proxyRowForSourceRow(sourceRow) : -1;
}

int GitHistoryFilterModel::sourceRowOfHash(const QString &hash) const
{
    return m_sourceHistory ? m_sourceHistory->rowOfHash(hash) : -1;
}

int GitHistoryFilterModel::sourceRowForProxyRow(int proxyRow) const
{
    if (!m_sourceHistory || proxyRow < 0 || proxyRow >= rowCount()) return -1;
    const QModelIndex sourceIndex = mapToSource(index(proxyRow, 0));
    return sourceIndex.isValid() ? sourceIndex.row() : -1;
}

int GitHistoryFilterModel::proxyRowForSourceRow(int sourceRow) const
{
    if (!m_sourceHistory || sourceRow < 0 || sourceRow >= m_sourceHistory->count()) return -1;
    const QModelIndex proxyIndex = mapFromSource(m_sourceHistory->index(sourceRow, 0));
    return proxyIndex.isValid() ? proxyIndex.row() : -1;
}

bool GitHistoryFilterModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const
{
    Q_UNUSED(sourceParent);
    if (m_normalizedQuery.isEmpty()) return true;
    if (!m_sourceHistory || sourceRow < 0 || sourceRow >= m_sourceHistory->count()) return false;

    const QVariantMap item = m_sourceHistory->itemAt(sourceRow);
    const auto matches = [this](const QString &value) {
        return value.contains(m_normalizedQuery, Qt::CaseInsensitive);
    };
    if (matches(item.value(kFieldSubject).toString()) || matches(item.value(kFieldShortHash).toString())
        || matches(item.value(kFieldHash).toString()) || matches(item.value(kFieldAuthor).toString())
        || matches(item.value(kFieldRefs).toString())) {
        return true;
    }

    const QVariantList decorations = item.value(kFieldDecorations).toList();
    for (const QVariant &entry : decorations) {
        if (matches(entry.toMap().value(kFieldLabel).toString())) return true;
    }
    return false;
}

void GitHistoryFilterModel::syncCount()
{
    const int current = rowCount();
    if (current == m_lastCount) return;
    m_lastCount = current;
    emit countChanged();
}
