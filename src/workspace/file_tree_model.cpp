#include "workspace/file_tree_model.h"

#include "core/product_paths.h"
#include "platform/process_containment.h"
#include "platform/script_launch.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLatin1StringView>
#include <QRegularExpression>
#include <QStringView>
#include <QUrl>
#include <QUuid>
#include <QtConcurrent>

#include <algorithm>
#include <utility>

namespace {
constexpr int kWatchCoalesceMs = 250;
constexpr int kMountedChildLimit = 32;
constexpr qint64 kSelfMutationWindowMs = 750;

enum CategoryBit : unsigned {
    kCategoryNone = 0,
    kCategoryBuild = 1u << 0,
    kCategoryTest = 1u << 1,
    kCategoryDependency = 1u << 2,
    kCategoryDocs = 1u << 3,
    kCategoryAssets = 1u << 4,
    kCategoryConfig = 1u << 5,
};

bool equalsIgnoreCase(QStringView value, QLatin1StringView literal)
{
    return value.compare(literal, Qt::CaseInsensitive) == 0;
}

unsigned segmentCategoryBit(QStringView segment)
{
    switch (segment.size()) {
    case 3: return equalsIgnoreCase(segment, QLatin1StringView("doc")) ? kCategoryDocs : kCategoryNone;
    case 4:
        if (equalsIgnoreCase(segment, QLatin1StringView("test"))
            || equalsIgnoreCase(segment, QLatin1StringView("spec")))
            return kCategoryTest;
        if (equalsIgnoreCase(segment, QLatin1StringView("venv"))) return kCategoryDependency;
        if (equalsIgnoreCase(segment, QLatin1StringView("docs"))) return kCategoryDocs;
        return kCategoryNone;
    case 5:
        if (equalsIgnoreCase(segment, QLatin1StringView("tests"))
            || equalsIgnoreCase(segment, QLatin1StringView("specs")))
            return kCategoryTest;
        if (equalsIgnoreCase(segment, QLatin1StringView(".venv"))) return kCategoryDependency;
        return kCategoryNone;
    case 6:
        if (equalsIgnoreCase(segment, QLatin1StringView(".cache"))) return kCategoryBuild;
        if (equalsIgnoreCase(segment, QLatin1StringView("vendor"))) return kCategoryDependency;
        if (equalsIgnoreCase(segment, QLatin1StringView("assets"))
            || equalsIgnoreCase(segment, QLatin1StringView("public"))
            || equalsIgnoreCase(segment, QLatin1StringView("static")))
            return kCategoryAssets;
        if (equalsIgnoreCase(segment, QLatin1StringView("config"))
            || equalsIgnoreCase(segment, QLatin1StringView(".codex")))
            return kCategoryConfig;
        return kCategoryNone;
    case 7:
        if (equalsIgnoreCase(segment, QLatin1StringView(".github"))
            || equalsIgnoreCase(segment, QLatin1StringView(".vscode")))
            return kCategoryConfig;
        return kCategoryNone;
    case 9:
        if (equalsIgnoreCase(segment, QLatin1StringView("generated"))) return kCategoryBuild;
        if (equalsIgnoreCase(segment, QLatin1StringView("__tests__"))) return kCategoryTest;
        if (equalsIgnoreCase(segment, QLatin1StringView("resources"))) return kCategoryAssets;
        return kCategoryNone;
    case 11: return equalsIgnoreCase(segment, QLatin1StringView("third_party")) ? kCategoryDependency : kCategoryNone;
    case 12: return equalsIgnoreCase(segment, QLatin1StringView("node_modules")) ? kCategoryDependency : kCategoryNone;
    default: return kCategoryNone;
    }
}

unsigned segmentCategoryMask(QStringView relativeDir)
{
    unsigned mask = kCategoryNone;
    qsizetype start = 0;
    while (start < relativeDir.size()) {
        const qsizetype slash = relativeDir.indexOf(QLatin1Char('/'), start);
        const QStringView segment = slash < 0 ? relativeDir.sliced(start) : relativeDir.sliced(start, slash - start);
        if (!segment.isEmpty()) mask |= segmentCategoryBit(segment);
        if (slash < 0) break;
        start = slash + 1;
    }
    return mask;
}

bool isBuildFileName(QStringView name)
{
    if (name.startsWith(QLatin1StringView("build"), Qt::CaseInsensitive)) return true;
    switch (name.size()) {
    case 3: return equalsIgnoreCase(name, QLatin1StringView("out"));
    case 4: return equalsIgnoreCase(name, QLatin1StringView("dist"));
    case 6: return equalsIgnoreCase(name, QLatin1StringView("target"));
    default: return false;
    }
}

bool isBuildSuffix(QStringView suffix)
{
    switch (suffix.size()) {
    case 1: return equalsIgnoreCase(suffix, QLatin1StringView("o"));
    case 3:
        return equalsIgnoreCase(suffix, QLatin1StringView("obj")) || equalsIgnoreCase(suffix, QLatin1StringView("dll"))
            || equalsIgnoreCase(suffix, QLatin1StringView("exe"));
    case 5:
        return equalsIgnoreCase(suffix, QLatin1StringView("cmake"))
            || equalsIgnoreCase(suffix, QLatin1StringView("ninja"));
    default: return false;
    }
}

QString categoryForEntry(unsigned parentDirMask, QStringView fileName, bool directory)
{
    if (isBuildFileName(fileName)) return QStringLiteral("build");
    const unsigned mask = parentDirMask | segmentCategoryBit(fileName);
    if (mask & kCategoryBuild) return QStringLiteral("build");
    if (mask & kCategoryTest) return QStringLiteral("test");
    if (mask & kCategoryDependency) return QStringLiteral("dependency");
    if (mask & kCategoryDocs) return QStringLiteral("docs");
    if (mask & kCategoryAssets) return QStringLiteral("assets");
    if (mask & kCategoryConfig) return QStringLiteral("config");
    if (!directory) {
        const qsizetype dot = fileName.lastIndexOf(QLatin1Char('.'));
        if (dot >= 0 && isBuildSuffix(fileName.sliced(dot + 1))) return QStringLiteral("build");
        if (fileName.contains(QLatin1StringView("test"), Qt::CaseInsensitive)
            || fileName.contains(QLatin1StringView("spec"), Qt::CaseInsensitive))
            return QStringLiteral("test");
    }
    return {};
}

QString relativeDirUnderRoot(const QString &dirPath, const QString &rootPath)
{
    const QString cleanDir = QDir::cleanPath(QDir::fromNativeSeparators(dirPath));
    const QString cleanRoot = QDir::cleanPath(QDir::fromNativeSeparators(rootPath));
    if (cleanRoot.isEmpty() || cleanDir == cleanRoot) return {};
    const QString prefix = cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : cleanRoot + QLatin1Char('/');
    if (cleanDir.startsWith(prefix)) return cleanDir.sliced(prefix.size());
    if (cleanRoot.size() >= 2 && cleanRoot.at(1) == QLatin1Char(':')
        && cleanDir.startsWith(prefix, Qt::CaseInsensitive))
        return cleanDir.sliced(prefix.size());
    const QString relative = QDir::fromNativeSeparators(QDir(cleanRoot).relativeFilePath(cleanDir));
    return relative == QLatin1String(".") ? QString() : relative;
}

QString normalizeWatchPath(const QString &path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path));
}

QString lexicalParentDir(const QString &cleanPath)
{
    const int slash = cleanPath.lastIndexOf(QLatin1Char('/'));
    if (slash < 0) return {};
    if (slash == 0) return QStringLiteral("/");
    if (slash == 2 && cleanPath.at(1) == QLatin1Char(':')) return cleanPath.left(3);
    return cleanPath.left(slash);
}

bool isGitRelativePath(const QString &normalizedRel)
{
    const QStringView view(normalizedRel);
    qsizetype start = 0;
    while (start <= view.size()) {
        const qsizetype slash = view.indexOf(QLatin1Char('/'), start);
        const QStringView segment = slash < 0 ? view.mid(start) : view.mid(start, slash - start);
        if (segment.compare(QLatin1String(".git"), Qt::CaseInsensitive) == 0) return true;
        if (slash < 0) break;
        start = slash + 1;
    }
    return false;
}

bool isLink(const QFileInfo &info)
{
    return info.isSymbolicLink() || info.isJunction();
}

// Resolve only symlinks/junctions to enforce root containment without extra handle opens.
QString containmentKey(const QString &path) {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(path) : canonical;
}

QString containmentKey(const QFileInfo &info)
{
    return isLink(info) ? containmentKey(info.absoluteFilePath()) : QDir::cleanPath(info.absoluteFilePath());
}

bool isSameOrInside(const QString &rootKey, const QString &candidate) {
    if (rootKey.isEmpty() || candidate.isEmpty()) {
        return false;
    }
    if (QString::compare(candidate, rootKey, Qt::CaseInsensitive) == 0) {
        return true;
    }
    const QString prefix = rootKey.endsWith(QLatin1Char('/')) ? rootKey : rootKey + QLatin1Char('/');
    return candidate.startsWith(prefix, Qt::CaseInsensitive);
}
}

FileTreeModel::FileTreeModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_watchCoalesce.setSingleShot(true);
    m_watchCoalesce.setInterval(kWatchCoalesceMs);
    m_watchCoalesce.setTimerType(Qt::CoarseTimer);
    connect(&m_watchCoalesce, &QTimer::timeout, this, &FileTreeModel::flushWatchedRefresh);
    connect(&m_watcher, &span::platform::DirectoryChangeWatcher::changed, this, &FileTreeModel::onWatchedPathsChanged);
}

FileTreeModel::~FileTreeModel()
{
    m_watchCoalesce.stop();
    m_watcher.stop();
    ++m_watchGeneration;
    ++m_loadGeneration;
    ++m_dirtyRefreshGeneration;
}

int FileTreeModel::mountedChildLimit()
{
    return kMountedChildLimit;
}

int FileTreeModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_nodes.size();
}

QVariant FileTreeModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_nodes.size()) {
        return {};
    }

    const auto &node = m_nodes.at(index.row());
    switch (role) {
    case NameRole:
        return node.name;
    case PathRole:
        return node.path;
    case DirectoryRole:
        return node.isDir;
    case DepthRole:
        return node.depth;
    case ExpandedRole:
        return node.expanded;
    case RootRole:
        return node.isRoot;
    case GitStatusRole: return node.gitStatus;
    case AggregateGitStatusRole: return node.aggregateGitStatus;
    case CategoryRole: return node.category;
    case LoadingRole: return node.loading;
    case RevealedRole:
        return node.revealed;
    default:
        return {};
    }
}

QHash<int, QByteArray> FileTreeModel::roleNames() const {
    return {
        {NameRole, "name"},
        {PathRole, "path"},
        {DirectoryRole, "isDir"},
        {DepthRole, "depth"},
        {ExpandedRole, "expanded"},
        {RootRole, "isRoot"},
        {GitStatusRole, "gitStatus"},
        {AggregateGitStatusRole, "aggregateGitStatus"},
        {CategoryRole, "category"},
        {LoadingRole, "loading"},
        {RevealedRole, "revealed"},
    };
}

QString FileTreeModel::rootPath() const {
    return m_rootPath;
}

QString FileTreeModel::errorMessage() const {
    return m_errorMessage;
}

bool FileTreeModel::canUndo() const {
    return !m_deleteStack.isEmpty();
}

bool FileTreeModel::busy() const {
    return m_busy;
}

int FileTreeModel::nodeCount() const { return m_nodes.size(); }

void FileTreeModel::setWatchActive(bool active)
{
    if (m_watchActive == active) return;
    m_watchActive = active;
    if (!active) {
        m_watchCoalesce.stop();
        m_watcher.stop();
        if (!m_rootPath.isEmpty()) m_dirtyWhilePaused = true;
        return;
    }
    if (m_rootPath.isEmpty()) return;
    m_watcher.watch(m_rootPath, span::platform::DirectoryChangeWatcher::WatchScope::NamesOnly);
    if (m_dirtyWhilePaused) {
        m_dirtyWhilePaused = false;
        m_watchFullRebuild = true;
        m_dirtyWatchDirs.clear();
        scheduleWatchedRefresh();
    }
}

bool FileTreeModel::watchActive() const
{
    return m_watchActive;
}

void FileTreeModel::setTrashRootForTesting(const QString &path) {
    m_trashRootForTesting = path;
}

void FileTreeModel::setCopyMovesForTesting(bool enabled) {
    m_copyMovesForTesting = enabled;
}

void FileTreeModel::setWatchCoalesceIntervalForTesting(int milliseconds) {
    m_watchCoalesce.setInterval(milliseconds);
}

void FileTreeModel::clearError() {
    setError(QString());
}

void FileTreeModel::openPathExternally(const QString &path) {
    const QString target = path.isEmpty() ? m_rootPath : path;
    if (!target.isEmpty() && pathIsInsideRoot(target)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(target));
    }
}

int FileTreeModel::rowForPath(const QString &path) const {
    if (path.isEmpty()) return -1;
    const QString clean = QDir::cleanPath(path);
    for (int i = 0; i < m_nodes.size(); ++i) {
        if (QDir::cleanPath(m_nodes.at(i).path) == clean) {
            return i;
        }
    }
    return -1;
}

bool FileTreeModel::canRunInProjectTerminal(int row) const {
    return !projectTerminalCommand(row).isEmpty();
}

QString FileTreeModel::projectTerminalCommand(int row) const
{
    if (row < 0 || row >= m_nodes.size()) {
        return {};
    }
    const Node &node = m_nodes.at(row);
    const QFileInfo info(node.path);
    if (node.isDir || !info.isFile() || !pathIsInsideRoot(node.path)) {
        return {};
    }
    QString path = info.canonicalFilePath();
    if (path.isEmpty()) {
        path = info.absoluteFilePath();
    }
    return span::platform::scriptCommandLine(QDir::toNativeSeparators(path));
}

QStringList FileTreeModel::independentTerminalArguments(int row) const {
    const QString commandLine = projectTerminalCommand(row);
    if (commandLine.isEmpty() || m_rootPath.isEmpty()) {
        return {};
    }
    QStringList arguments{
        QStringLiteral("--terminal"),
        QStringLiteral("--cwd"),
        m_rootPath,
        QStringLiteral("--command"),
        commandLine,
    };
    const QString dataDir = span::core::ProductPaths::rootOverride();
    if (!dataDir.isEmpty()) {
        arguments << QStringLiteral("--data-dir") << QDir::toNativeSeparators(dataDir);
    }
    return arguments;
}

bool FileTreeModel::runInIndependentTerminal(int row) {
    const QStringList arguments = independentTerminalArguments(row);
    if (arguments.isEmpty()) {
        return false;
    }
    QString launchError;
    const quint32 processId = span::platform::process::startOwnedProcess(
        QCoreApplication::applicationFilePath(), arguments, m_rootPath, &launchError);
    if (processId == 0) {
        setError(launchError.isEmpty()
                     ? tr("Failed to start the independent terminal window.")
                     : tr("Failed to start the independent terminal window: %1")
                           .arg(launchError));
        return false;
    }
    return true;
}

void FileTreeModel::setGitStatusMap(const QVariantMap &statuses, const QString &repositoryRoot)
{
    QHash<QString, QString> next;
    next.reserve(statuses.size());
    for (auto it = statuses.cbegin(); it != statuses.cend(); ++it)
        next.insert(QDir::fromNativeSeparators(it.key()), it.value().toString());
    const QString cleanRoot = QDir::cleanPath(repositoryRoot);
    const bool rootChanged = cleanRoot != m_repositoryRoot;
    if (next == m_gitStatuses && !rootChanged) return;
    m_gitStatuses = std::move(next);
    m_repositoryRoot = cleanRoot;
    m_repositoryRootPrefix = cleanRoot.isEmpty()
        ? QString()
        : (cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : cleanRoot + QLatin1Char('/'));
    rebuildAggregateGitStatuses();

    int rangeStart = -1;
    for (int i = 0; i < m_nodes.size(); ++i) {
        Node &node = m_nodes[i];
        if (rootChanged) node.relRepoPath = relativeRepositoryPath(node.path);
        const QString nextGit = gitStatusForRelative(node.relRepoPath);
        const QString nextAggregate = node.isDir ? aggregateGitStatusForRelative(node.relRepoPath, nextGit) : nextGit;
        if (node.gitStatus != nextGit || node.aggregateGitStatus != nextAggregate) {
            node.gitStatus = nextGit;
            node.aggregateGitStatus = nextAggregate;
            if (rangeStart < 0) rangeStart = i;
        } else if (rangeStart >= 0) {
            emit dataChanged(index(rangeStart, 0), index(i - 1, 0), {GitStatusRole, AggregateGitStatusRole});
            rangeStart = -1;
        }
    }
    if (rangeStart >= 0) {
        emit dataChanged(index(rangeStart, 0), index(m_nodes.size() - 1, 0), {GitStatusRole, AggregateGitStatusRole});
    }
}

QString FileTreeModel::relativeRepositoryPath(const QString &path) const
{
    if (m_repositoryRoot.isEmpty()) return {};
    if (path == m_repositoryRoot) return QStringLiteral(".");
    if (path.startsWith(m_repositoryRootPrefix)) return path.sliced(m_repositoryRootPrefix.size());
    if (m_repositoryRoot.size() >= 2 && m_repositoryRoot.at(1) == QLatin1Char(':')) {
        if (path.compare(m_repositoryRoot, Qt::CaseInsensitive) == 0) return QStringLiteral(".");
        if (path.startsWith(m_repositoryRootPrefix, Qt::CaseInsensitive))
            return path.sliced(m_repositoryRootPrefix.size());
    }
    return QDir::fromNativeSeparators(QDir(m_repositoryRoot).relativeFilePath(path));
}

QString FileTreeModel::gitStatusForRelative(const QString &relative) const
{
    if (relative.isEmpty() || relative == QLatin1String(".")) return {};
    const QString exact = m_gitStatuses.value(relative);
    if (!exact.isEmpty()) return exact;
    QString prefix = relative;
    while (true) {
        const qsizetype slash = prefix.lastIndexOf(QLatin1Char('/'));
        if (slash < 0) break;
        prefix.truncate(slash);
        if (m_gitStatuses.value(prefix) == QLatin1String("ignored")) return QStringLiteral("ignored");
    }
    return {};
}

QString FileTreeModel::gitStatusForPath(const QString &path) const
{
    return gitStatusForRelative(relativeRepositoryPath(path));
}

int FileTreeModel::gitStatusPriority(const QString &status) {
    if (status == QStringLiteral("conflict")) return 6;
    if (status == QStringLiteral("deleted")) return 5;
    if (status == QStringLiteral("modified") || status == QStringLiteral("type-changed")) return 4;
    if (status == QStringLiteral("renamed") || status == QStringLiteral("copied")) return 3;
    if (status == QStringLiteral("added")) return 2;
    return 0;
}

void FileTreeModel::rebuildAggregateGitStatuses() {
    m_aggregateStatuses.clear();
    for (auto it = m_gitStatuses.cbegin(); it != m_gitStatuses.cend(); ++it) {
        const int priority = gitStatusPriority(it.value());
        if (priority <= 0)
            continue;
        QString prefix = it.key();
        while (true) {
            auto existing = m_aggregateStatuses.find(prefix);
            if (existing == m_aggregateStatuses.end()
                || gitStatusPriority(existing.value()) < priority)
                m_aggregateStatuses.insert(prefix, it.value());
            const int slash = prefix.lastIndexOf(QLatin1Char('/'));
            if (slash < 0)
                break;
            prefix = prefix.left(slash);
        }
        auto root = m_aggregateStatuses.find(QString());
        if (root == m_aggregateStatuses.end()
            || gitStatusPriority(root.value()) < priority)
            m_aggregateStatuses.insert(QString(), it.value());
    }
}

QString FileTreeModel::aggregateGitStatusForRelative(const QString &relative, const QString &directStatus) const
{
    if (m_repositoryRoot.isEmpty()) return {};
    const QString key = (relative == QLatin1String(".")) ? QString() : relative;
    const QString aggregate = m_aggregateStatuses.value(key);
    return aggregate.isEmpty() ? directStatus : aggregate;
}

void FileTreeModel::populateNodeGitStatus(Node &node) const
{
    node.relRepoPath = relativeRepositoryPath(node.path);
    node.gitStatus = gitStatusForRelative(node.relRepoPath);
    node.aggregateGitStatus =
        node.isDir ? aggregateGitStatusForRelative(node.relRepoPath, node.gitStatus) : node.gitStatus;
}

void FileTreeModel::setRootPath(const QString &path) {
    if (path.trimmed().isEmpty()) {
        clearRoot();
        return;
    }
    const QFileInfo info(path);
    if (!info.exists() || !info.isDir()) {
        setError(tr("Root path is not a directory: %1").arg(path));
        return;
    }

    const QString canonical = info.canonicalFilePath();
    if (m_rootPath == canonical) {
        return;
    }

    const quint64 generation = ++m_loadGeneration;
    ++m_watchGeneration;
    m_watchCoalesce.stop();
    m_dirtyWhilePaused = !m_watchActive;
    m_watchFullRebuild = false;
    m_dirtyWatchDirs.clear();
    m_selfMutations.clear();
    m_activeMoveMutations.clear();
    beginAsyncLoad();
    clearQueuedDirtyRefresh();
    beginResetModel();
    m_rootPath = canonical;
    m_nodes.clear();
    Node root;
    root.name = info.fileName().isEmpty() ? canonical : info.fileName();
    root.path = canonical;
    root.isDir = true;
    root.expanded = true;
    root.depth = 0;
    root.isRoot = true;
    populateNodeGitStatus(root);
    m_nodes.push_back(std::move(root));
    endResetModel();
    if (m_watchActive) {
        m_watcher.watch(canonical, span::platform::DirectoryChangeWatcher::WatchScope::NamesOnly);
    } else {
        m_watcher.stop();
    }
    setError(QString());
    auto *watcher = new QFutureWatcher<QVector<Node>>(this);
    connect(watcher, &QFutureWatcher<QVector<Node>>::finished, this, [this, watcher, generation, canonical]() {
        QVector<Node> children = watcher->result();
        watcher->deleteLater();
        if (generation == m_loadGeneration && m_rootPath == canonical
            && !m_nodes.isEmpty()) {
            if (!children.isEmpty()) {
                for (Node &child : children) populateNodeGitStatus(child);
                beginInsertRows({}, 1, children.size());
                for (const Node &child : children)
                    m_nodes.push_back(child);
                endInsertRows();
            }
            m_nodes[0].loaded = true;
            m_nodes[0].keepMounted = children.size() <= kMountedChildLimit;
            m_nodes[0].revealed = true;
        }
        endAsyncLoad();
    });
    watcher->setFuture(QtConcurrent::run([canonical]() {
        return readChildrenForRoot(canonical, 1, canonical);
    }));
}

void FileTreeModel::clearRoot() {
    if (m_rootPath.isEmpty() && m_nodes.isEmpty()) {
        return;
    }
    m_watchCoalesce.stop();
    m_watcher.stop();
    m_dirtyWhilePaused = false;
    m_watchFullRebuild = false;
    m_dirtyWatchDirs.clear();
    m_selfMutations.clear();
    m_activeMoveMutations.clear();
    ++m_watchGeneration;
    ++m_loadGeneration;
    clearQueuedDirtyRefresh();
    beginResetModel();
    m_rootPath.clear();
    m_nodes.clear();
    endResetModel();
}

void FileTreeModel::refresh() {
    refreshPreservingExpansion(true);
}

void FileTreeModel::refreshPreservingExpansion(bool reportBusy) {
    if (m_rootPath.isEmpty()) {
        return;
    }
    QSet<QString> expanded;
    for (const Node &node : m_nodes) {
        if (node.isDir && node.expanded)
            expanded.insert(node.path);
    }
    const QSet<QString> mounted = mountedDirectoryPaths();
    const QString rootPath = m_rootPath;
    const quint64 watchGeneration = m_watchGeneration;
    const quint64 loadGeneration = reportBusy ? ++m_loadGeneration : m_loadGeneration;
    if (reportBusy) {
        beginAsyncLoad();
        clearQueuedDirtyRefresh();
    } else {
        ++m_pendingSilentRebuilds;
    }
    auto *watcher = new QFutureWatcher<QVector<Node>>(this);
    connect(watcher, &QFutureWatcher<QVector<Node>>::finished, this,
            [this, watcher, rootPath, watchGeneration, loadGeneration, reportBusy]() {
        const QVector<Node> nodes = watcher->result();
        watcher->deleteLater();
        const bool stale =
            m_rootPath != rootPath || m_watchGeneration != watchGeneration || loadGeneration != m_loadGeneration;
        if (!stale)
            applyRebuiltTree(nodes);
        if (reportBusy)
            endAsyncLoad();
        else
            m_pendingSilentRebuilds = qMax(0, m_pendingSilentRebuilds - 1);
        if (m_pendingSilentRebuilds == 0 && m_watchActive && (m_watchFullRebuild || !m_dirtyWatchDirs.isEmpty())
            && !m_watchCoalesce.isActive()) {
            scheduleWatchedRefresh();
        }
    });
    watcher->setFuture(QtConcurrent::run([rootPath, expanded, mounted]() {
        return buildMountedTree(rootPath, expanded, mounted);
    }));
}

void FileTreeModel::toggleExpanded(int row) {
    if (row < 0 || row >= m_nodes.size() || !m_nodes.at(row).isDir) {
        return;
    }

    if (m_nodes.at(row).expanded) {
        m_nodes[row].expanded = false;
        m_nodes[row].loading = false;
        emit dataChanged(index(row), index(row), {ExpandedRole, LoadingRole});
        if (m_nodes.at(row).keepMounted && m_nodes.at(row).loaded) {
            updateDescendantReveal(row);
            return;
        }
        collapseRemovingDescendants(row);
        return;
    }

    m_nodes[row].expanded = true;
    emit dataChanged(index(row), index(row), {ExpandedRole});
    if (m_nodes.at(row).keepMounted && m_nodes.at(row).loaded) {
        m_nodes[row].loading = false;
        emit dataChanged(index(row), index(row), {LoadingRole});
        updateDescendantReveal(row);
        return;
    }
    m_nodes[row].loading = true;
    emit dataChanged(index(row), index(row), {LoadingRole});
    loadChildren(row);
}

QString FileTreeModel::newChildPath(const QString &parentPath, const QString &name) {
    if (!validateName(name)) {
        return {};
    }
    QString parent = parentPath.isEmpty() ? m_rootPath : parentPath;
    if (QFileInfo(parent).isFile()) {
        parent = QFileInfo(parent).dir().absolutePath();
    }
    if (parent.isEmpty() || !pathIsInsideRoot(parent)) {
        setError(tr("Parent path is outside the project root."));
        return {};
    }
    const QString path = QDir(parent).filePath(name.trimmed());
    if (!pathIsInsideRoot(path)) {
        setError(tr("Path is outside the project root."));
        return {};
    }
    return path;
}

void FileTreeModel::createFile(const QString &parentPath, const QString &name) {
    const QString path = newChildPath(parentPath, name);
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo::exists(path)) {
        setError(tr("Path already exists: %1").arg(path));
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        setError(tr("Could not create file: %1").arg(path));
        return;
    }
    file.close();
    recordSelfMutation(path, false);
    refreshDirtyDirectories({lexicalParentDir(normalizeWatchPath(path))}, true);
    setError(QString());
    emit operationCompleted(tr("Created file %1").arg(name.trimmed()));
}

void FileTreeModel::createFolder(const QString &parentPath, const QString &name) {
    const QString path = newChildPath(parentPath, name);
    if (path.isEmpty()) {
        return;
    }
    if (!QDir().mkpath(path)) {
        setError(tr("Could not create folder: %1").arg(path));
        return;
    }
    recordSelfMutation(path, false);
    refreshDirtyDirectories({lexicalParentDir(normalizeWatchPath(path))}, true);
    setError(QString());
    emit operationCompleted(tr("Created folder %1").arg(name.trimmed()));
}

void FileTreeModel::renamePath(const QString &from, const QString &name) {
    if (from.isEmpty() || !pathIsInsideRoot(from) || !validateName(name)) {
        return;
    }
    const QString cleanFrom = QDir::cleanPath(from);
    const QString cleanRoot = QDir::cleanPath(m_rootPath);
    if (cleanFrom == cleanRoot) {
        return;
    }
    const QString to = QFileInfo(from).dir().filePath(name.trimmed());
    if (!pathIsInsideRoot(to)) {
        setError(tr("Destination is outside the project root."));
        return;
    }
    const bool sameFileCaseOnly = (QString::compare(cleanFrom, QDir::cleanPath(to), Qt::CaseInsensitive) == 0);
    if (!sameFileCaseOnly && QFileInfo::exists(to)) {
        setError(tr("Path already exists: %1").arg(to));
        return;
    }
    const QString newName = name.trimmed();
    const bool isDir = QFileInfo(from).isDir();
    beginSelfMove(from, isDir);
    beginSelfMove(to, isDir);
    movePathAsync(from, to, [this, from, to, newName, isDir](bool ok) {
        endSelfMove(from, ok, isDir);
        endSelfMove(to, ok, isDir);
        if (!ok) {
            setError(tr("Could not rename: %1").arg(from));
            return;
        }
        emit pathRenamed(from, to);
        refreshDirtyDirectories({lexicalParentDir(normalizeWatchPath(from))}, true);
        setError(QString());
        emit operationCompleted(tr("Renamed to %1").arg(newName));
    });
}

void FileTreeModel::deletePath(const QString &path) {
    if (path.isEmpty() || !pathIsInsideRoot(path)) {
        setError(tr("Path is outside the project root."));
        return;
    }
    const QString cleanPath = QDir::cleanPath(path);
    const QString cleanRoot = QDir::cleanPath(m_rootPath);
    if (cleanPath == cleanRoot) {
        return;
    }
    const QString trashRoot = m_trashRootForTesting.isEmpty()
        ? defaultTrashRoot()
        : m_trashRootForTesting;
    if (!QDir().mkpath(trashRoot)) {
        setError(tr("Could not create the internal trash directory: %1")
                     .arg(QDir::toNativeSeparators(trashRoot)));
        return;
    }
    const QString stamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMddhhmmsszzz"));
    const QString baseName = QFileInfo(path).fileName();
    // Unique suffix avoids collisions for same-millisecond deletes in undo stack.
    QString target;
    for (int attempt = 0; attempt < 1000; ++attempt) {
        const QString unique = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
        const QString candidate = QDir(trashRoot).filePath(
            QStringLiteral("%1_%2_%3").arg(stamp, unique, baseName));
        if (!QFileInfo::exists(candidate)) {
            target = candidate;
            break;
        }
    }
    if (target.isEmpty()) {
        setError(tr("Could not allocate a unique trash path for: %1")
                     .arg(QDir::toNativeSeparators(path)));
        return;
    }

    const bool isDir = QFileInfo(path).isDir();
    beginSelfMove(path, isDir);
    movePathAsync(path, target, [this, path, target, isDir](bool ok) {
        endSelfMove(path, ok, isDir);
        if (!ok) {
            setError(tr("Could not move item to trash: %1").arg(path));
            return;
        }
        m_deleteStack.push_back({path, target});
        emit pathDeleted(path);
        refreshDirtyDirectories({lexicalParentDir(normalizeWatchPath(path))}, true);
        setError(QString());
        emit canUndoChanged();
        emit operationCompleted(tr("Moved to internal trash - undo available"));
    });
}

void FileTreeModel::undoLastDelete() {
    if (m_deleteStack.isEmpty()) {
        setError(tr("Nothing to undo."));
        return;
    }
    const auto op = m_deleteStack.constLast();
    if (QFileInfo::exists(op.originalPath)) {
        setError(tr("Original path already exists: %1").arg(op.originalPath));
        return;
    }
    const bool isDir = QFileInfo(op.trashPath).isDir();
    beginSelfMove(op.originalPath, isDir);
    movePathAsync(op.trashPath, op.originalPath, [this, op, isDir](bool ok) {
        endSelfMove(op.originalPath, ok, isDir);
        if (!ok) {
            setError(tr("Could not restore: %1").arg(op.originalPath));
            return;
        }
        if (!m_deleteStack.isEmpty()
            && m_deleteStack.constLast().trashPath == op.trashPath) {
            m_deleteStack.removeLast();
            emit canUndoChanged();
        }
        emit pathRestored(op.originalPath);
        refreshDirtyDirectories({lexicalParentDir(normalizeWatchPath(op.originalPath))}, true);
        setError(QString());
        emit operationCompleted(tr("Delete undone"));
    });
}

QVector<FileTreeModel::Node> FileTreeModel::readChildrenForRoot(
    const QString &path, int depth, const QString &rootPath) {
    QVector<Node> children;
    QDir dir(path);
    const auto entries = dir.entryInfoList(
        QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot | QDir::Readable,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);

    const QString rootKey = containmentKey(rootPath);
    const QString relativeDir = relativeDirUnderRoot(path, rootPath);
    const unsigned dirCategoryMask = segmentCategoryMask(relativeDir);
    children.reserve(entries.size());
    for (const auto &entry : entries) {
        const QString fileName = entry.fileName();
        if (fileName == QLatin1String(".git") || !isSameOrInside(rootKey, containmentKey(entry))) {
            continue;
        }
        const bool isDir = entry.isDir();
        Node child;
        child.name = fileName;
        child.path = entry.absoluteFilePath();
        child.category = categoryForEntry(dirCategoryMask, fileName, isDir);
        child.isDir = isDir;
        child.depth = depth;
        children.push_back(std::move(child));
    }
    return children;
}

int FileTreeModel::descendantEnd(int row) const {
    const int depth = m_nodes.at(row).depth;
    int end = row;
    for (int i = row + 1; i < m_nodes.size(); ++i) {
        if (m_nodes.at(i).depth <= depth) {
            break;
        }
        end = i;
    }
    return end;
}

bool FileTreeModel::pathIsInsideRoot(const QString &path) const {
    if (m_rootPath.isEmpty() || path.trimmed().isEmpty()) {
        return false;
    }
    // Resolve only links under canonical m_rootPath (or lexically outside paths).
    const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (!isSameOrInside(m_rootPath, clean)) return isSameOrInside(m_rootPath, containmentKey(clean));
    for (QString current = clean; current.size() > m_rootPath.size() && isSameOrInside(m_rootPath, current);
         current = QFileInfo(current).path()) {
        if (isLink(QFileInfo(current))) return isSameOrInside(m_rootPath, containmentKey(clean));
    }
    return true;
}

void FileTreeModel::loadChildren(int row) {
    if (row < 0 || row >= m_nodes.size())
        return;
    const QString path = m_nodes.at(row).path;
    const int depth = m_nodes.at(row).depth + 1;
    const QString rootPath = m_rootPath;
    const quint64 generation = m_loadGeneration;
    const quint64 token = ++m_nodes[row].loadToken;
    beginAsyncLoad();
    auto *watcher = new QFutureWatcher<QVector<Node>>(this);
    connect(watcher, &QFutureWatcher<QVector<Node>>::finished, this, [this, watcher, path, generation, token]() {
        QVector<Node> children = watcher->result();
        watcher->deleteLater();
        if (generation == m_loadGeneration) {
            int row = -1;
            for (int i = 0; i < m_nodes.size(); ++i) {
                if (m_nodes.at(i).path == path) {
                    row = i;
                    break;
                }
            }
            if (row >= 0 && m_nodes.at(row).loadToken == token
                && m_nodes.at(row).expanded && !m_nodes.at(row).loaded) {
                if (!children.isEmpty()) {
                    for (Node &child : children) populateNodeGitStatus(child);
                    beginInsertRows({}, row + 1, row + children.size());
                    insertNodes(row + 1, children.cbegin(), children.cend());
                    endInsertRows();
                }
                m_nodes[row].loaded = true;
                m_nodes[row].loading = false;
                applyKeepMounted(row, children.size());
                emit dataChanged(index(row), index(row), {LoadingRole});
            } else if (row >= 0 && m_nodes.at(row).loadToken == token) {
                m_nodes[row].loading = false;
                emit dataChanged(index(row), index(row), {LoadingRole});
            }
        }
        endAsyncLoad();
    });
    watcher->setFuture(QtConcurrent::run([path, depth, rootPath]() {
        return readChildrenForRoot(path, depth, rootPath);
    }));
}

void FileTreeModel::beginAsyncLoad() {
    ++m_pendingAsyncLoads;
    if (m_pendingAsyncLoads == 1)
        setBusy(true);
}

void FileTreeModel::endAsyncLoad() {
    m_pendingAsyncLoads = qMax(0, m_pendingAsyncLoads - 1);
    if (m_pendingAsyncLoads == 0)
        setBusy(false);
}

void FileTreeModel::setError(const QString &message) {
    if (m_errorMessage == message) {
        return;
    }
    m_errorMessage = message;
    if (m_busy && !message.trimmed().isEmpty())
        m_progressFailed = true;
    emit errorMessageChanged();
}

void FileTreeModel::setBusy(bool value) {
    if (m_busy == value)
        return;
    m_busy = value;
    if (value) {
        m_progressFailed = false;
        emit progressStarted(m_progressTitle.isEmpty()
                                 ? tr("Loading files")
                                 : m_progressTitle);
        emit progressChanged(-1, {});
    }
    emit busyChanged();
    if (!value) {
        emit progressFinished(
            m_progressFailed ? span::core::OperationOutcome::Failed
                             : span::core::OperationOutcome::Succeeded,
            m_progressFailed ? m_errorMessage : QString());
        m_progressTitle.clear();
    }
}

QSet<QString> FileTreeModel::mountedDirectoryPaths() const {
    QSet<QString> paths;
    for (const Node &node : m_nodes) {
        if (node.isDir && node.loaded && (node.expanded || node.keepMounted))
            paths.insert(node.path);
    }
    return paths;
}

void FileTreeModel::applyKeepMounted(int row, int childCount) {
    if (row < 0 || row >= m_nodes.size())
        return;
    m_nodes[row].keepMounted = childCount <= kMountedChildLimit;
}

void FileTreeModel::collapseRemovingDescendants(int row) {
    m_nodes[row].loaded = false;
    m_nodes[row].keepMounted = false;
    ++m_nodes[row].loadToken;
    const int end = descendantEnd(row);
    if (end > row) {
        beginRemoveRows({}, row + 1, end);
        m_nodes.erase(m_nodes.begin() + row + 1, m_nodes.begin() + end + 1);
        endRemoveRows();
    }
}

void FileTreeModel::updateDescendantReveal(int parentRow) {
    const int end = descendantEnd(parentRow);
    if (end <= parentRow)
        return;
    computeReveal(m_nodes, parentRow, end);
    emit dataChanged(index(parentRow + 1), index(end), {RevealedRole});
}

void FileTreeModel::computeReveal(QVector<Node> &nodes, int parentRow, int end) {
    QVector<int> ancestors{parentRow};
    for (int i = parentRow + 1; i <= end; ++i) {
        while (nodes.at(ancestors.constLast()).depth >= nodes.at(i).depth)
            ancestors.removeLast();
        const Node &parent = nodes.at(ancestors.constLast());
        nodes[i].revealed = parent.expanded && parent.revealed;
        ancestors.push_back(i);
    }
}

QVector<FileTreeModel::Node> FileTreeModel::buildMountedTree(
    const QString &rootPath,
    const QSet<QString> &expanded,
    const QSet<QString> &mounted) {
    QVector<Node> nodes;
    const QFileInfo info(rootPath);
    Node root;
    root.name = info.fileName().isEmpty() ? rootPath : info.fileName();
    root.path = rootPath;
    root.isDir = true;
    root.expanded = expanded.contains(rootPath);
    root.isRoot = true;
    root.revealed = true;
    root.depth = 0;
    nodes.push_back(std::move(root));

    const auto appendChildren = [&](auto &&self, int parentRow) -> void {
        const QString path = nodes.at(parentRow).path;
        const int depth = nodes.at(parentRow).depth + 1;
        const QVector<Node> children = readChildrenForRoot(path, depth, rootPath);
        const bool keepMounted = children.size() <= kMountedChildLimit;
        const bool expandedParent = nodes.at(parentRow).expanded;
        const bool wantMounted = mounted.contains(path);
        if (!expandedParent && !(wantMounted && keepMounted)) {
            nodes[parentRow].loaded = false;
            nodes[parentRow].keepMounted = false;
            return;
        }
        nodes[parentRow].loaded = true;
        nodes[parentRow].keepMounted = keepMounted;
        for (const Node &child : children) {
            nodes.push_back(child);
            if (!child.isDir) continue;
            const int childRow = nodes.size() - 1;
            nodes[childRow].expanded = expanded.contains(child.path);
            if (nodes.at(childRow).expanded || mounted.contains(child.path)) self(self, childRow);
        }
    };

    if (nodes[0].expanded || mounted.contains(rootPath))
        appendChildren(appendChildren, 0);

    computeReveal(nodes, 0, nodes.size() - 1);
    return nodes;
}

bool FileTreeModel::sameTreeStructure(const QVector<Node> &left,
                                     const QVector<Node> &right) {
    if (left.size() != right.size())
        return false;
    for (int i = 0; i < left.size(); ++i) {
        const Node &a = left.at(i);
        const Node &b = right.at(i);
        if (a.path != b.path || a.name != b.name || a.category != b.category || a.isDir != b.isDir || a.depth != b.depth
            || a.expanded != b.expanded || a.revealed != b.revealed || a.loaded != b.loaded || a.loading != b.loading)
            return false;
    }
    return true;
}

void FileTreeModel::insertNodes(int row, QVector<Node>::const_iterator first, QVector<Node>::const_iterator last)
{
    const qsizetype count = last - first;
    m_nodes.insert(row, count, Node());
    std::copy(first, last, m_nodes.begin() + row);
}

void FileTreeModel::applyRebuiltTree(QVector<Node> nodes) {
    if (sameTreeStructure(m_nodes, nodes)) {
        for (int i = 0; i < m_nodes.size(); ++i)
            m_nodes[i].keepMounted = nodes.at(i).keepMounted;
        return;
    }
    // Diff old/new pre-order lists in place so QML views keep delegates and scroll.
    QSet<QString> pendingOld;
    for (const Node &node : std::as_const(m_nodes)) pendingOld.insert(node.path);
    QSet<QString> rebuilt;
    for (const Node &node : std::as_const(nodes)) rebuilt.insert(node.path);

    const auto removeRows = [this, &pendingOld](int first, int last) {
        beginRemoveRows({}, first, last);
        for (int i = first; i <= last; ++i) pendingOld.remove(m_nodes.at(i).path);
        m_nodes.erase(m_nodes.begin() + first, m_nodes.begin() + last + 1);
        endRemoveRows();
    };

    int row = 0;
    int next = 0;
    while (next < nodes.size()) {
        const Node &target = nodes.at(next);
        if (row < m_nodes.size() && m_nodes.at(row).path == target.path) {
            Node &node = m_nodes[row];
            const bool visibleChange = node.name != target.name || node.category != target.category
                || node.isDir != target.isDir || node.depth != target.depth || node.expanded != target.expanded
                || node.revealed != target.revealed || node.loading != target.loading;
            const bool preserveToken = target.loading && !target.loaded;
            const quint64 token = preserveToken ? node.loadToken : node.loadToken + 1;
            const bool reuseGit =
                node.isDir == target.isDir && target.relRepoPath.isEmpty() && !node.relRepoPath.isEmpty();
            const QString savedRel = node.relRepoPath;
            const QString savedGit = node.gitStatus;
            const QString savedAggregate = node.aggregateGitStatus;
            node = target;
            node.loadToken = token;
            if (reuseGit) {
                node.relRepoPath = savedRel;
                node.gitStatus = savedGit;
                node.aggregateGitStatus = savedAggregate;
            } else if (node.relRepoPath.isEmpty() && !m_repositoryRoot.isEmpty()) {
                populateNodeGitStatus(node);
            }
            pendingOld.remove(target.path);
            if (visibleChange) emit dataChanged(index(row), index(row));
            ++row;
            ++next;
            continue;
        }
        if (row < m_nodes.size() && !rebuilt.contains(m_nodes.at(row).path)) {
            int last = row;
            while (last + 1 < m_nodes.size() && !rebuilt.contains(m_nodes.at(last + 1).path)) ++last;
            removeRows(row, last);
            continue;
        }
        if (!pendingOld.contains(target.path)) {
            int last = next;
            while (last + 1 < nodes.size() && !pendingOld.contains(nodes.at(last + 1).path)) ++last;
            for (int k = next; k <= last; ++k) {
                if (nodes.at(k).relRepoPath.isEmpty() && !m_repositoryRoot.isEmpty()) populateNodeGitStatus(nodes[k]);
            }
            const int count = last - next + 1;
            beginInsertRows({}, row, row + count - 1);
            insertNodes(row, nodes.cbegin() + next, nodes.cbegin() + last + 1);
            endInsertRows();
            row += count;
            next = last + 1;
            continue;
        }
        removeRows(row, row);
    }
    if (row < m_nodes.size()) removeRows(row, m_nodes.size() - 1);
}

void FileTreeModel::clearQueuedDirtyRefresh()
{
    ++m_dirtyRefreshGeneration;
    m_dirtyRefreshInFlight = false;
    m_queuedDirtyDirs.clear();
    if (std::exchange(m_queuedDirtyReportBusy, false)) {
        endAsyncLoad();
    }
}

void FileTreeModel::refreshDirtyDirectories(QSet<QString> dirtyDirs, bool reportBusy)
{
    if (m_rootPath.isEmpty() || dirtyDirs.isEmpty()) return;
    if (reportBusy && !m_nodes.isEmpty() && !m_nodes.at(0).loaded) {
        refreshPreservingExpansion(true);
        return;
    }

    if (m_dirtyRefreshInFlight) {
        m_queuedDirtyDirs.unite(dirtyDirs);
        if (reportBusy && !m_queuedDirtyReportBusy) {
            m_queuedDirtyReportBusy = true;
            beginAsyncLoad();
        }
        return;
    }

    QVector<QPair<QString, int>> targets;
    for (const Node &node : std::as_const(m_nodes)) {
        if (!node.isDir || !node.loaded || (!node.expanded && !node.keepMounted)) continue;
        if (dirtyDirs.contains(normalizeWatchPath(node.path))) {
            targets.append({node.path, node.depth + 1});
        }
    }
    if (targets.isEmpty()) return;

    const QString rootPath = m_rootPath;
    const quint64 watchGeneration = m_watchGeneration;
    const quint64 loadGeneration = m_loadGeneration;
    const quint64 dirtyGen = ++m_dirtyRefreshGeneration;
    m_dirtyRefreshInFlight = true;
    if (reportBusy)
        beginAsyncLoad();
    else
        ++m_pendingSilentRebuilds;

    using DirtyMap = QHash<QString, QVector<Node>>;
    auto *watcher = new QFutureWatcher<DirtyMap>(this);
    connect(watcher, &QFutureWatcher<DirtyMap>::finished, this,
            [this, watcher, rootPath, watchGeneration, loadGeneration, dirtyGen, reportBusy]() {
                const DirtyMap childrenByDir = watcher->result();
                watcher->deleteLater();
                const bool current = dirtyGen == m_dirtyRefreshGeneration;
                const bool stale = !current || m_rootPath != rootPath || m_watchGeneration != watchGeneration
                    || loadGeneration != m_loadGeneration;
                if (!stale) applyDirtyDirectories(childrenByDir);
                if (current) {
                    m_dirtyRefreshInFlight = false;
                    if (!m_queuedDirtyDirs.isEmpty()) {
                        const bool nextReportBusy = std::exchange(m_queuedDirtyReportBusy, false);
                        refreshDirtyDirectories(std::exchange(m_queuedDirtyDirs, {}), nextReportBusy);
                        if (nextReportBusy) endAsyncLoad();
                    }
                }
                if (reportBusy)
                    endAsyncLoad();
                else
                    m_pendingSilentRebuilds = qMax(0, m_pendingSilentRebuilds - 1);
                if (m_pendingSilentRebuilds == 0 && m_watchActive && (m_watchFullRebuild || !m_dirtyWatchDirs.isEmpty())
                    && !m_watchCoalesce.isActive()) {
                    scheduleWatchedRefresh();
                }
            });
    watcher->setFuture(QtConcurrent::run([targets, rootPath]() {
        DirtyMap result;
        result.reserve(targets.size());
        for (const auto &target : targets) {
            result.insert(target.first, readChildrenForRoot(target.first, target.second, rootPath));
        }
        return result;
    }));
}

void FileTreeModel::applyDirtyDirectories(const QHash<QString, QVector<Node>> &childrenByDir)
{
    if (m_nodes.isEmpty() || childrenByDir.isEmpty()) return;

    const auto hasDirtyDescendant = [&childrenByDir](const QString &dirPath) {
        const QString prefix = dirPath.endsWith(QLatin1Char('/')) ? dirPath : dirPath + QLatin1Char('/');
        for (auto it = childrenByDir.cbegin(); it != childrenByDir.cend(); ++it) {
            if (it.key().startsWith(prefix)) return true;
        }
        return false;
    };

    QVector<Node> nextNodes;
    nextNodes.reserve(m_nodes.size());

    const auto rebuildSubtree = [&](auto &&self, int row, int end) -> void {
        const Node &cur = m_nodes.at(row);
        const int outRow = int(nextNodes.size());
        nextNodes.push_back(cur);
        if (!cur.isDir) return;

        const auto it = childrenByDir.constFind(cur.path);
        if (it != childrenByDir.cend() && cur.loaded) {
            const QVector<Node> &fresh = it.value();
            const bool keepMounted = fresh.size() <= kMountedChildLimit;
            if (!cur.expanded && !keepMounted) {
                nextNodes[outRow].loaded = false;
                nextNodes[outRow].keepMounted = false;
                return;
            }
            nextNodes[outRow].loaded = true;
            nextNodes[outRow].keepMounted = keepMounted;

            QHash<QString, QPair<int, int>> existingChildren;
            for (int child = row + 1; child <= end;) {
                const int childEnd = descendantEnd(child);
                existingChildren.insert(m_nodes.at(child).path, {child, childEnd});
                child = childEnd + 1;
            }
            for (const Node &candidate : fresh) {
                const auto existing = existingChildren.constFind(candidate.path);
                if (existing != existingChildren.cend() && m_nodes.at(existing->first).isDir == candidate.isDir) {
                    if (candidate.isDir)
                        self(self, existing->first, existing->second);
                    else
                        nextNodes.push_back(m_nodes.at(existing->first));
                } else {
                    Node added = candidate;
                    populateNodeGitStatus(added);
                    nextNodes.push_back(std::move(added));
                }
            }
            return;
        }

        if (row == end) return;
        if (!hasDirtyDescendant(cur.path)) {
            for (int i = row + 1; i <= end; ++i) nextNodes.push_back(m_nodes.at(i));
            return;
        }
        for (int child = row + 1; child <= end;) {
            const int childEnd = descendantEnd(child);
            self(self, child, childEnd);
            child = childEnd + 1;
        }
    };

    rebuildSubtree(rebuildSubtree, 0, int(m_nodes.size()) - 1);
    if (!nextNodes.isEmpty()) computeReveal(nextNodes, 0, int(nextNodes.size()) - 1);
    applyRebuiltTree(std::move(nextNodes));
}

void FileTreeModel::recordSelfMutation(const QString &path, bool subtree)
{
    const QString normalized = normalizeWatchPath(path);
    if (normalized.isEmpty()) return;
    if (!m_selfMutationClock.isValid()) m_selfMutationClock.start();
    const qint64 now = m_selfMutationClock.elapsed();
    m_selfMutations.erase(std::remove_if(m_selfMutations.begin(), m_selfMutations.end(),
                                         [now](const SelfMutation &entry) { return now > entry.expiresMs; }),
                          m_selfMutations.end());
    m_selfMutations.push_back(SelfMutation{normalized, now + kSelfMutationWindowMs, subtree});
}

void FileTreeModel::beginSelfMove(const QString &path, bool subtree)
{
    const QString normalized = normalizeWatchPath(path);
    if (normalized.isEmpty()) return;
    m_activeMoveMutations.push_back(SelfMutation{normalized, 0, subtree});
}

void FileTreeModel::endSelfMove(const QString &path, bool ok, bool subtree)
{
    const QString normalized = normalizeWatchPath(path);
    for (int i = 0; i < m_activeMoveMutations.size(); ++i) {
        if (m_activeMoveMutations.at(i).path == normalized) {
            m_activeMoveMutations.removeAt(i);
            break;
        }
    }
    if (ok) recordSelfMutation(normalized, subtree);
}

bool FileTreeModel::consumeSelfMutation(const QString &normalizedFullPath)
{
    const auto matches = [&normalizedFullPath](const SelfMutation &entry) {
        if (QString::compare(normalizedFullPath, entry.path, Qt::CaseInsensitive) == 0) return true;
        if (!entry.subtree) return false;
        const QString prefix = entry.path.endsWith(QLatin1Char('/')) ? entry.path : entry.path + QLatin1Char('/');
        return normalizedFullPath.startsWith(prefix, Qt::CaseInsensitive);
    };
    for (const SelfMutation &active : std::as_const(m_activeMoveMutations)) {
        if (matches(active)) return true;
    }
    if (m_selfMutations.isEmpty()) return false;
    const qint64 now = m_selfMutationClock.isValid() ? m_selfMutationClock.elapsed() : 0;
    m_selfMutations.erase(std::remove_if(m_selfMutations.begin(), m_selfMutations.end(),
                                         [now](const SelfMutation &entry) { return now > entry.expiresMs; }),
                          m_selfMutations.end());
    for (int i = 0; i < m_selfMutations.size(); ++i) {
        if (matches(m_selfMutations.at(i))) {
            if (!m_selfMutations.at(i).subtree) m_selfMutations.removeAt(i);
            return true;
        }
    }
    return false;
}

void FileTreeModel::scheduleWatchedRefresh()
{
    if (m_rootPath.isEmpty() || !m_watchActive) return;
    m_watchCoalesce.start();
}

void FileTreeModel::flushWatchedRefresh()
{
    if (m_rootPath.isEmpty() || !m_watchActive) return;
    if (!m_watchFullRebuild && m_dirtyWatchDirs.isEmpty()) return;
    if (m_busy || m_pendingAsyncLoads > 0 || m_pendingSilentRebuilds > 0) {
        m_watchCoalesce.start();
        return;
    }
    if (std::exchange(m_watchFullRebuild, false)) {
        m_dirtyWatchDirs.clear();
        refreshPreservingExpansion(false);
        return;
    }
    refreshDirtyDirectories(std::exchange(m_dirtyWatchDirs, {}), false);
}

void FileTreeModel::onWatchedPathsChanged(const QStringList &relativePaths)
{
    if (m_rootPath.isEmpty() || !m_watchActive) return;
    if (relativePaths.isEmpty()) {
        m_watchFullRebuild = true;
        m_dirtyWatchDirs.clear();
        scheduleWatchedRefresh();
        return;
    }
    if (m_watchFullRebuild) {
        scheduleWatchedRefresh();
        return;
    }

    const QString normalizedRoot = normalizeWatchPath(m_rootPath);
    const QString rootPrefix =
        normalizedRoot.endsWith(QLatin1Char('/')) ? normalizedRoot : normalizedRoot + QLatin1Char('/');
    QSet<QString> mountedDirs;
    mountedDirs.insert(normalizedRoot);
    for (const QString &dir : mountedDirectoryPaths()) mountedDirs.insert(normalizeWatchPath(dir));
    for (const Node &node : std::as_const(m_nodes)) {
        if (node.isDir && node.expanded && !node.path.isEmpty()) mountedDirs.insert(normalizeWatchPath(node.path));
    }

    bool dirty = false;
    for (const QString &rel : relativePaths) {
        const QString normalizedRel = QDir::fromNativeSeparators(rel);
        if (isGitRelativePath(normalizedRel)) continue;
        const QString full = normalizeWatchPath(rootPrefix + normalizedRel);
        if (full != normalizedRoot && !full.startsWith(rootPrefix)) continue;
        if (consumeSelfMutation(full)) continue;

        if (full == normalizedRoot || mountedDirs.contains(full)) {
            m_dirtyWatchDirs.insert(full);
            dirty = true;
        }
        const QString parentDir = lexicalParentDir(full);
        if (!parentDir.isEmpty() && mountedDirs.contains(parentDir)) {
            m_dirtyWatchDirs.insert(parentDir);
            dirty = true;
        }
        const QString fullPrefix = full.endsWith(QLatin1Char('/')) ? full : full + QLatin1Char('/');
        for (const QString &mounted : std::as_const(mountedDirs)) {
            if (mounted.startsWith(fullPrefix)) {
                m_dirtyWatchDirs.insert(mounted);
                dirty = true;
            }
        }
    }
    if (dirty) scheduleWatchedRefresh();
}
