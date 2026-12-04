#include "documents/document_manager.h"

#include "core/core_constants.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringDecoder>
#include <QUuid>
#include <QtConcurrent>

#include <algorithm>

namespace {
constexpr qint64 kMaximumTextBytes = 8 * 1024 * 1024;
constexpr qint64 kProgressReportBytes = 1024 * 1024;
constexpr int kPersistDelayMs = 250;
constexpr int kExternalChangeSettleMs = 80;
}

DocumentManager::DocumentManager(QObject *parent) : QAbstractListModel(parent) {
    m_persistTimer.setSingleShot(true);
    m_persistTimer.setInterval(kPersistDelayMs);
    connect(&m_persistTimer, &QTimer::timeout, this, &DocumentManager::flush);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        const QString key = normalizedPath(path);
        const quint64 generation = ++m_externalChangeGenerations[key];
        QTimer::singleShot(kExternalChangeSettleMs, this, [this, path, key, generation]() {
            if (m_externalChangeGenerations.value(key) != generation) {
                return;
            }
            handleExternalChange(path);
        });
    });
    connect(this, &DocumentManager::errorOccurred, this,
            [this](const QString &message) {
                if (m_progressDepth > 0)
                    m_progressError = message.trimmed();
            });
}

bool DocumentManager::loading() const
{
    return m_progressDepth > 0 || !m_loadingDocumentIds.isEmpty();
}

bool DocumentManager::loadingAt(int index) const
{
    if (index < 0 || index >= m_documents.size())
        return false;
    return m_loadingDocumentIds.contains(m_documents.at(index).id);
}

void DocumentManager::beginLoading(const QString &title)
{
    if (m_progressDepth == 0)
        m_progressError.clear();
    ++m_progressDepth;
    emit progressStarted(title);
    emit progressChanged(-1, {});
    if (m_progressDepth == 1 || !m_loadingDocumentIds.isEmpty())
        emit loadingChanged();
}

void DocumentManager::endLoading()
{
    const bool wasLoading = m_progressDepth > 0;
    m_progressDepth = qMax(0, m_progressDepth - 1);
    if ((wasLoading && m_progressDepth == 0) || m_loadingDocumentIds.isEmpty())
        emit loadingChanged();
    if (m_progressDepth > 0)
        return;
    emit progressFinished(
        m_progressError.isEmpty()
            ? span::core::OperationOutcome::Succeeded
            : span::core::OperationOutcome::Failed,
        m_progressError);
    m_progressError.clear();
}

void DocumentManager::markDocumentLoading(qulonglong id, bool loading)
{
    const bool had = m_loadingDocumentIds.contains(id);
    if (loading == had)
        return;
    if (loading)
        m_loadingDocumentIds.insert(id);
    else
        m_loadingDocumentIds.remove(id);
    emit loadingChanged();
}

void DocumentManager::setOwnerScope(const QString &projectPath,
                                    const QString &tileId)
{
    Q_ASSERT(m_connectionName.isEmpty());
    m_ownerProjectPath = QDir::cleanPath(projectPath);
    m_ownerTileId = tileId;
}

void DocumentManager::setGitStatusResolver(GitStatusResolver resolver)
{
    m_gitStatusResolver = std::move(resolver);
    refreshGitStatuses();
}

void DocumentManager::setDiffGitStatusResolver(DiffGitStatusResolver resolver)
{
    m_diffGitStatusResolver = std::move(resolver);
    refreshGitStatuses();
}

void DocumentManager::refreshGitStatuses()
{
    if (!m_documents.isEmpty()) {
        emit dataChanged(index(0), index(int(m_documents.size()) - 1), {GitStatusRole, DiffStatusRole});
    }
    if (activeIsDiff()) {
        emit activeDocumentChanged();
    }
}

DocumentManager::~DocumentManager() {
    flush();
    if (!m_connectionName.isEmpty()) {
        {
            auto db = QSqlDatabase::database(m_connectionName, false);
            if (db.isValid()) db.close();
        }
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

int DocumentManager::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_documents.size();
}

QVariant DocumentManager::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_documents.size()) return {};
    const auto &document = m_documents.at(index.row());
    switch (role) {
    case PathRole: return document.path;
    case NameRole: return document.name;
    case MissingRole: return document.missing;
    case ModifiedRole: return document.modified;
    case ConflictRole: return document.externalConflict;
    case GitStatusRole: return resolvedGitStatus(document);
    case IsDiffRole: return document.isDiff;
    case DiffScopeRole: return document.diffScope;
    case DiffCommitRole: return document.diffCommit;
    case DiffFilePathRole: return document.diffFilePath;
    case DiffOldPathRole: return document.diffOldPath;
    case DiffStatusRole: return document.isDiff ? resolvedGitStatus(document) : QString();
    default: return {};
    }
}

QHash<int, QByteArray> DocumentManager::roleNames() const {
    return {{PathRole, "path"},
            {NameRole, "name"},
            {MissingRole, "missing"},
            {ModifiedRole, "modified"},
            {ConflictRole, "externalConflict"},
            {GitStatusRole, "gitStatus"},
            {IsDiffRole, "isDiff"},
            {DiffScopeRole, "diffScope"},
            {DiffCommitRole, "diffCommit"},
            {DiffFilePathRole, "diffFilePath"},
            {DiffOldPathRole, "diffOldPath"},
            {DiffStatusRole, "diffStatus"}};
}

bool DocumentManager::initialize(const QString &databasePath) {
    if (!m_connectionName.isEmpty()) return true;
    m_connectionName = QStringLiteral("spantui-documents-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto db = QSqlDatabase::addDatabase(span::core::kSqliteDriver, m_connectionName);
    db.setDatabaseName(databasePath);
    if (!db.open()) {
        // Drop half-open connection so a later initialize() retries.
        emit errorOccurred(db.lastError().text());
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
        m_connectionName.clear();
        return false;
    }
    QSqlQuery pragma(db);
    pragma.exec(QStringLiteral("pragma journal_mode=WAL"));
    pragma.exec(span::core::kSqliteBusyTimeoutPragma);
    restore();
    return true;
}

int DocumentManager::activeIndex() const { return m_activeIndex; }
const DocumentManager::Document *DocumentManager::activeDocument() const {
    return m_activeIndex >= 0 && m_activeIndex < m_documents.size() ? &m_documents.at(m_activeIndex) : nullptr;
}
DocumentManager::Document *DocumentManager::activeDocument() {
    return m_activeIndex >= 0 && m_activeIndex < m_documents.size() ? &m_documents[m_activeIndex] : nullptr;
}
QString DocumentManager::activeName() const { const auto *d = activeDocument(); return d ? d->name : QString(); }
QString DocumentManager::activePath() const
{
    const auto *d = activeDocument();
    return d ? d->path : QString();
}
QString DocumentManager::activeRelativePath() const
{
    const auto *d = activeDocument();
    if (!d) return {};
    if (d->isDiff) return d->diffFilePath;
    if (!m_ownerProjectPath.isEmpty()) {
        const QString relative = QDir::fromNativeSeparators(QDir(m_ownerProjectPath).relativeFilePath(d->path));
        if (!relative.isEmpty() && relative != QLatin1String("..") && !relative.startsWith(QStringLiteral("../"))) {
            return relative;
        }
    }
    return d->name;
}
QString DocumentManager::activeText() const { const auto *d = activeDocument(); return d ? d->text : QString(); }
bool DocumentManager::activeMarkdown() const { const auto *d = activeDocument(); return d && d->markdown; }
bool DocumentManager::activeMissing() const { const auto *d = activeDocument(); return d && d->missing; }
bool DocumentManager::activeModified() const
{
    const auto *d = activeDocument();
    return d && d->modified;
}
bool DocumentManager::activeConflict() const
{
    const auto *d = activeDocument();
    return d && d->externalConflict;
}
QString DocumentManager::activeLineEnding() const
{
    const auto *d = activeDocument();
    return (d && d->crlf) ? QStringLiteral("CRLF") : QStringLiteral("LF");
}
QString DocumentManager::activeEncoding() const
{
    const auto *d = activeDocument();
    return (d && d->utf8Bom) ? QStringLiteral("UTF-8 BOM") : QStringLiteral("UTF-8");
}
int DocumentManager::activeContentRevision() const
{
    const auto *d = activeDocument();
    return d ? d->contentRevision : 0;
}
bool DocumentManager::activeIsDiff() const
{
    const auto *d = activeDocument();
    return d && d->isDiff;
}
QString DocumentManager::activeDiffScope() const
{
    const auto *d = activeDocument();
    return d ? d->diffScope : QString();
}
QString DocumentManager::activeDiffCommit() const
{
    const auto *d = activeDocument();
    return d ? d->diffCommit : QString();
}
QString DocumentManager::activeDiffFilePath() const
{
    const auto *d = activeDocument();
    return d ? d->diffFilePath : QString();
}
QString DocumentManager::activeDiffOldPath() const
{
    const auto *d = activeDocument();
    return d ? d->diffOldPath : QString();
}
QString DocumentManager::activeDiffStatus() const
{
    const auto *d = activeDocument();
    return d ? resolvedGitStatus(*d) : QString();
}

int DocumentManager::indexForCanonicalPath(const QString &path) const
{
    QString canonical = QFileInfo(path).canonicalFilePath();
    if (canonical.isEmpty()) {
        canonical = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    }
    for (int i = 0; i < m_documents.size(); ++i) {
        if (m_documents.at(i).isDiff) continue;
        if (QDir::cleanPath(m_documents.at(i).path)
                .compare(canonical, Qt::CaseInsensitive) == 0) {
            return i;
        }
    }
    return -1;
}

int DocumentManager::indexForDiff(const QString &scope, const QString &commitHash, const QString &filePath) const
{
    const QString normalizedFile = normalizedRelativeDiffPath(filePath);
    if (normalizedFile.isEmpty()) return -1;
    const QString effectiveCommit = scope == QLatin1String("commit") ? commitHash.trimmed() : QString();
    for (int i = 0; i < m_documents.size(); ++i) {
        const Document &doc = m_documents.at(i);
        if (doc.isDiff && doc.diffScope == scope && doc.diffCommit == effectiveCommit
            && doc.diffFilePath == normalizedFile) {
            return i;
        }
    }
    return -1;
}

QString DocumentManager::resolvedGitStatus(const Document &document) const
{
    if (!document.isDiff) {
        return m_gitStatusResolver ? m_gitStatusResolver(document.path) : QString();
    }
    if (document.diffScope == QLatin1String("changes") && m_diffGitStatusResolver) {
        if (const std::optional<QString> live = m_diffGitStatusResolver(document.diffFilePath)) {
            return *live;
        }
    }
    return document.diffStatus;
}

QString DocumentManager::textAt(int index) const {
    return index >= 0 && index < m_documents.size() ? m_documents.at(index).text : QString();
}
QString DocumentManager::pathAt(int index) const {
    return index >= 0 && index < m_documents.size() ? m_documents.at(index).path : QString();
}
int DocumentManager::cursorAt(int index) const {
    return index >= 0 && index < m_documents.size() ? m_documents.at(index).cursor : 0;
}
bool DocumentManager::modifiedAt(int index) const
{
    return index >= 0 && index < m_documents.size() ? m_documents.at(index).modified : false;
}
bool DocumentManager::conflictAt(int index) const
{
    return index >= 0 && index < m_documents.size() ? m_documents.at(index).externalConflict : false;
}
int DocumentManager::contentRevisionAt(int index) const
{
    return index >= 0 && index < m_documents.size() ? m_documents.at(index).contentRevision : 0;
}

QString DocumentManager::gitStatusAt(int index) const
{
    if (index < 0 || index >= m_documents.size()) return {};
    return resolvedGitStatus(m_documents.at(index));
}
QUrl DocumentManager::activeBaseUrl() const {
    const auto *d = activeDocument();
    return (d && !d->isDiff) ? QUrl::fromLocalFile(QFileInfo(d->path).absolutePath() + QDir::separator()) : QUrl();
}

QString DocumentManager::normalizedPath(const QString &path) {
    QFileInfo info(path);
    const QString result = info.exists() ? info.canonicalFilePath() : info.absoluteFilePath();
    return QDir::fromNativeSeparators(QDir::cleanPath(result));
}

QString DocumentManager::normalizedRelativeDiffPath(const QString &path)
{
    QString normalized = QDir::fromNativeSeparators(path.trimmed());
    if (normalized.isEmpty() || normalized.contains(QLatin1Char('\0')) || normalized.startsWith(QLatin1Char('/'))) {
        return {};
    }
    if (normalized.size() >= 2 && normalized.at(1) == QLatin1Char(':')) {
        return {};
    }
    normalized = QDir::cleanPath(normalized);
    if (normalized.isEmpty() || normalized == QLatin1String(".") || normalized == QLatin1String("..")
        || normalized.startsWith(QStringLiteral("../")) || QFileInfo(normalized).isAbsolute()) {
        return {};
    }
    return normalized;
}

bool DocumentManager::isSafeCommitId(const QString &hash)
{
    static const QRegularExpression re(QStringLiteral("^[0-9a-fA-F]{7,64}$"));
    return re.match(hash).hasMatch();
}

void DocumentManager::normalizeLineEndings(QString &text) {
    if (text.contains(QStringLiteral("\r\n")))
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    else
        text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
}

bool DocumentManager::isMarkdownPath(const QString &path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QStringLiteral("md") || suffix == QStringLiteral("markdown")
        || suffix == QStringLiteral("mdown");
}

void DocumentManager::applyRead(Document &document, const ReadResult &read) {
    document.text = read.text;
    document.diskText = read.text;
    document.pendingExternalText.clear();
    document.diskMtime = read.mtime;
    document.pendingExternalMtime = 0;
    document.utf8Bom = read.bom;
    document.crlf = read.crlf;
    document.modified = false;
    document.externalConflict = false;
    ++document.contentRevision;
}

DocumentManager::ReadResult DocumentManager::readTextFile(const QString &path) {
    ReadResult result;
    QFileInfo info(path);
    if (!info.exists() || !info.isFile()) { result.error = tr("File no longer exists: %1").arg(path); return result; }
    if (info.size() > kMaximumTextBytes) { result.error = tr("File is larger than 8 MiB: %1").arg(info.fileName()); return result; }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { result.error = file.errorString(); return result; }
    QByteArray bytes;
    bytes.reserve(int(info.size()));
    while (!file.atEnd()) {
        const QByteArray chunk = file.read(256 * 1024);
        if (chunk.isEmpty() && file.error() != QFile::NoError) {
            result.error = file.errorString();
            return result;
        }
        bytes.append(chunk);
    }
    if (bytes.contains('\0')) { result.error = tr("Binary files cannot be opened: %1").arg(info.fileName()); return result; }
    result.bom = bytes.startsWith("\xEF\xBB\xBF");
    if (result.bom) bytes.remove(0, 3);
    result.crlf = bytes.contains("\r\n");
    QStringDecoder decoder(QStringDecoder::Utf8);
    result.text = decoder.decode(bytes);
    if (decoder.hasError()) { result.text.clear(); result.error = tr("File is not valid UTF-8: %1").arg(info.fileName()); return result; }
    normalizeLineEndings(result.text);
    result.ok = true;
    result.mtime = info.lastModified().toMSecsSinceEpoch();
    return result;
}

void DocumentManager::readDocumentAsync(qulonglong documentId, const QString &path, const QString &title,
                                        std::function<void(int, const ReadResult &)> apply)
{
    beginLoading(title);
    markDocumentLoading(documentId, true);
    // Drop stale async read if an external change superseded it.
    const quint64 generation = m_externalChangeGenerations.value(normalizedPath(path));
    auto *watcher = new QFutureWatcher<ReadResult>(this);
    connect(watcher, &QFutureWatcher<ReadResult>::finished, this,
            [this, watcher, documentId, path, generation, apply = std::move(apply)]() {
                const ReadResult read = watcher->result();
                watcher->deleteLater();
                int row = -1;
                for (int i = 0; i < m_documents.size(); ++i) {
                    if (m_documents.at(i).id == documentId) {
                        row = i;
                        break;
                    }
                }
                if (m_externalChangeGenerations.value(normalizedPath(path)) != generation) row = -1;
                apply(row, read);
                markDocumentLoading(documentId, false);
                endLoading();
            });
    watcher->setFuture(QtConcurrent::run([path]() { return readTextFile(path); }));
}

int DocumentManager::indexForPath(const QString &path) const {
    const QString normalized = normalizedPath(path);
    for (int i = 0; i < m_documents.size(); ++i) {
        if (m_documents.at(i).isDiff) continue;
        if (QString::compare(m_documents.at(i).path, normalized, Qt::CaseInsensitive) == 0) return i;
    }
    return -1;
}

bool DocumentManager::openFile(const QString &path) {
    const QString normalized = normalizedPath(path);
    const int existing = indexForPath(normalized);
    if (existing >= 0) {
        handleExternalChange(m_documents.at(existing).path);
        activate(existing);
        return true;
    }
    if (QFileInfo(normalized).size() >= kProgressReportBytes) {
        const QString title = tr("Opening %1").arg(QFileInfo(normalized).fileName());
        const int row = m_documents.size();
        const qulonglong documentId = m_nextDocumentId++;
        beginInsertRows({}, row, row);
        Document document;
        document.id = documentId;
        document.path = normalized;
        document.name = QFileInfo(normalized).fileName();
        document.markdown = isMarkdownPath(normalized);
        m_documents.push_back(document);
        endInsertRows();
        emit countChanged();
        activate(row);
        readDocumentAsync(documentId, normalized, title, [this, normalized](int row, const ReadResult &read) {
            if (row < 0) {
                m_pendingOpenLocations.remove(normalized);
                return;
            }
            if (!read.ok) {
                m_pendingOpenLocations.remove(normalized);
                emit errorOccurred(read.error);
                closeDocument(row);
                return;
            }
            Document &opened = m_documents[row];
            applyRead(opened, read);
            const auto location = m_pendingOpenLocations.take(normalized);
            if (location.first > 0) {
                int position = 0;
                for (int line = 1; line < location.first; ++line) {
                    const int next = opened.text.indexOf(QLatin1Char('\n'), position);
                    if (next < 0) {
                        position = opened.text.size();
                        break;
                    }
                    position = next + 1;
                }
                const int lineEnd = opened.text.indexOf(QLatin1Char('\n'), position);
                opened.cursor = std::min(
                    lineEnd < 0 ? int(opened.text.size()) : lineEnd,
                    position + std::max(0, location.second - 1));
            }
            watchPath(normalized);
            // Emit activeDocumentChanged once text arrives so preview rebuilds.
            if (row == m_activeIndex) {
                emit activeTextChanged();
                emit activeDocumentChanged();
            }
            schedulePersist();
        });
        return true;
    }
    const ReadResult read = readTextFile(normalized);
    if (!read.ok) { emit errorOccurred(read.error); return false; }
    const int row = m_documents.size();
    beginInsertRows({}, row, row);
    Document document;
    document.id = m_nextDocumentId++;
    document.path = normalized;
    document.name = QFileInfo(normalized).fileName();
    applyRead(document, read);
    document.markdown = isMarkdownPath(normalized);
    m_documents.push_back(document);
    endInsertRows();
    emit countChanged();
    watchPath(normalized);
    activate(row);
    schedulePersist();
    return true;
}

bool DocumentManager::openFileAt(const QString &path, int oneBasedLine, int oneBasedColumn) {
    const QString normalized = normalizedPath(path);
    if (indexForPath(normalized) < 0
        && QFileInfo(normalized).size() >= kProgressReportBytes) {
        m_pendingOpenLocations.insert(
            normalized, {std::max(1, oneBasedLine),
                         std::max(1, oneBasedColumn)});
        if (!openFile(normalized)) {
            m_pendingOpenLocations.remove(normalized);
            return false;
        }
        return true;
    }
    if (!openFile(path)) return false;
    Document *document = activeDocument(); if (!document) return false;
    int position = 0;
    const int targetLine = std::max(1, oneBasedLine);
    for (int line = 1; line < targetLine; ++line) {
        const int next = document->text.indexOf(QLatin1Char('\n'), position);
        if (next < 0) { position = document->text.size(); break; }
        position = next + 1;
    }
    const int lineEnd = document->text.indexOf(QLatin1Char('\n'), position);
    position = std::min(lineEnd < 0 ? int(document->text.size()) : lineEnd,
                        position + std::max(0, oneBasedColumn - 1));
    document->cursor = position;
    return true;
}

bool DocumentManager::openDiff(const QString &scope, const QString &commitHash, const QString &filePath,
                               const QString &oldPath, const QString &status)
{
    const bool isCommit = scope == QLatin1String("commit");
    if (!isCommit && scope != QLatin1String("changes")) return false;
    const QString effectiveCommit = isCommit ? commitHash.trimmed() : QString();
    if (isCommit && !isSafeCommitId(effectiveCommit)) return false;
    const QString normalizedFile = normalizedRelativeDiffPath(filePath);
    if (normalizedFile.isEmpty()) return false;
    QString normalizedOld;
    if (!oldPath.trimmed().isEmpty()) {
        normalizedOld = normalizedRelativeDiffPath(oldPath);
        if (normalizedOld.isEmpty()) return false;
        if (normalizedOld == normalizedFile) normalizedOld.clear();
    }

    const int existing = indexForDiff(scope, effectiveCommit, normalizedFile);
    if (existing >= 0) {
        Document &doc = m_documents[existing];
        QVector<int> roles;
        if (!normalizedOld.isEmpty() && doc.diffOldPath != normalizedOld) {
            doc.diffOldPath = normalizedOld;
            roles.push_back(DiffOldPathRole);
        }
        if (!status.isEmpty() && doc.diffStatus != status) {
            doc.diffStatus = status;
            roles.push_back(DiffStatusRole);
            roles.push_back(GitStatusRole);
        }
        if (!roles.isEmpty()) {
            notifyDocument(existing, roles);
            if (existing == m_activeIndex) emit activeDocumentChanged();
        }
        if (existing == m_activeIndex) {
            emit documentActivated();
        } else {
            activate(existing);
        }
        return true;
    }

    const int row = m_documents.size();
    beginInsertRows({}, row, row);
    Document document;
    document.id = m_nextDocumentId++;
    document.isDiff = true;
    document.path = normalizedFile;
    document.name = QFileInfo(normalizedFile).fileName();
    document.diffScope = scope;
    document.diffCommit = effectiveCommit;
    document.diffFilePath = normalizedFile;
    document.diffOldPath = normalizedOld;
    document.diffStatus = status.isEmpty() ? QStringLiteral("modified") : status;
    m_documents.push_back(std::move(document));
    endInsertRows();
    emit countChanged();
    activate(row);
    return true;
}

void DocumentManager::activate(int index) {
    if (index < 0 || index >= m_documents.size() || index == m_activeIndex) return;
    m_activeIndex = index;
    emit activeDocumentChanged();
    emit activeTextChanged();
    emit activeStateChanged();
    emit documentActivated();
    schedulePersist();
}

void DocumentManager::setDocumentCursor(int index, int position) {
    if (index < 0 || index >= m_documents.size()) return;
    Document &document = m_documents[index];
    if (document.isDiff) return;
    document.cursor = std::clamp(position, 0, int(document.text.size()));
    schedulePersist();
}

void DocumentManager::setDocumentText(int index, const QString &text, int cursorPosition)
{
    if (index < 0 || index >= m_documents.size()) {
        return;
    }
    Document &document = m_documents[index];
    if (document.isDiff) {
        return;
    }
    QString normalized = text;
    normalizeLineEndings(normalized);

    const bool textChanged = (document.text != normalized);
    if (textChanged) {
        document.text = normalized;
    }
    if (cursorPosition >= 0) {
        document.cursor = std::clamp(cursorPosition, 0, int(document.text.size()));
    } else {
        document.cursor = std::clamp(document.cursor, 0, int(document.text.size()));
    }

    const bool prevModified = document.modified;
    const bool prevConflict = document.externalConflict;
    if (document.externalConflict && document.text == document.pendingExternalText) {
        document.diskText = document.pendingExternalText;
        document.diskMtime = document.pendingExternalMtime;
        document.utf8Bom = document.pendingExternalBom;
        document.crlf = document.pendingExternalCrlf;
        document.pendingExternalText.clear();
        document.externalConflict = false;
    }
    document.modified = (document.text != document.diskText);

    QVector<int> roles;
    if (document.modified != prevModified) {
        roles.push_back(ModifiedRole);
    }
    if (document.externalConflict != prevConflict) {
        roles.push_back(ConflictRole);
    }
    if (!roles.isEmpty()) {
        notifyDocument(index, roles);
    }
    if (index == m_activeIndex) {
        if (textChanged) {
            emit activeTextChanged();
        }
        if (!roles.isEmpty()) {
            emit activeStateChanged();
        }
    }
    schedulePersist();
}

bool DocumentManager::saveDocument(int index)
{
    if (index < 0 || index >= m_documents.size()) {
        return false;
    }
    Document &document = m_documents[index];
    if (document.isDiff || document.path.isEmpty()) {
        return false;
    }

    QString serialized = document.text;
    if (document.crlf) {
        serialized.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
    }
    QByteArray payload;
    const QByteArray utf8 = serialized.toUtf8();
    payload.reserve(utf8.size() + (document.utf8Bom ? 3 : 0));
    if (document.utf8Bom) {
        payload.append("\xEF\xBB\xBF", 3);
    }
    payload.append(utf8);

    QSaveFile file(document.path);
    if (!file.open(QIODevice::WriteOnly)) {
        emit errorOccurred(tr("Could not save %1: %2").arg(document.name, file.errorString()));
        return false;
    }
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        emit errorOccurred(tr("Could not save %1: %2").arg(document.name, file.errorString()));
        return false;
    }
    if (!file.commit()) {
        emit errorOccurred(tr("Could not save %1: %2").arg(document.name, file.errorString()));
        return false;
    }

    document.diskText = document.text;
    document.pendingExternalText.clear();
    document.pendingExternalMtime = 0;
    document.diskMtime = QFileInfo(document.path).lastModified().toMSecsSinceEpoch();
    document.modified = false;
    document.missing = false;
    document.externalConflict = false;
    rewatchPath(document.path);

    notifyDocument(index, {MissingRole, ModifiedRole, ConflictRole});
    if (index == m_activeIndex) {
        emit activeStateChanged();
        emit activeDocumentChanged();
    }
    schedulePersist();
    return true;
}

bool DocumentManager::saveActiveDocument()
{
    return saveDocument(m_activeIndex);
}

void DocumentManager::keepLocalChanges(int index)
{
    if (index < 0 || index >= m_documents.size()) {
        return;
    }
    Document &document = m_documents[index];
    if (document.isDiff || !document.externalConflict) {
        return;
    }
    document.diskText = document.pendingExternalText;
    document.diskMtime = document.pendingExternalMtime;
    document.utf8Bom = document.pendingExternalBom;
    document.crlf = document.pendingExternalCrlf;
    document.pendingExternalText.clear();
    document.pendingExternalMtime = 0;
    document.externalConflict = false;
    document.modified = (document.text != document.diskText);

    notifyDocument(index, {ModifiedRole, ConflictRole});
    if (index == m_activeIndex) {
        emit activeStateChanged();
        emit activeDocumentChanged();
    }
    schedulePersist();
}

bool DocumentManager::reloadFromDisk(int index)
{
    if (index < 0 || index >= m_documents.size()) {
        return false;
    }
    Document &document = m_documents[index];
    if (document.isDiff) {
        return false;
    }
    const ReadResult read = readTextFile(document.path);
    if (!read.ok) {
        document.missing = !QFileInfo::exists(document.path);
        notifyDocument(index, {MissingRole});
        if (index == m_activeIndex) {
            emit activeDocumentChanged();
        }
        emit errorOccurred(read.error);
        return false;
    }
    applyRead(document, read);
    document.missing = false;
    document.cursor = std::clamp(document.cursor, 0, int(document.text.size()));
    rewatchPath(document.path);
    notifyDocument(index, {MissingRole, ModifiedRole, ConflictRole});
    if (index == m_activeIndex) {
        emit activeStateChanged();
        emit activeTextChanged();
        emit activeDocumentChanged();
    }
    schedulePersist();
    return true;
}

bool DocumentManager::closeDocument(int index) {
    if (index < 0 || index >= m_documents.size()) return false;
    const bool isDiff = m_documents.at(index).isDiff;
    const QString path = m_documents.at(index).path;
    const qulonglong documentId = m_documents.at(index).id;
    markDocumentLoading(documentId, false);
    beginRemoveRows({}, index, index);
    m_documents.removeAt(index);
    endRemoveRows();
    if (!isDiff && m_watcher.files().contains(path) && indexForPath(path) < 0) m_watcher.removePath(path);
    if (m_documents.isEmpty()) m_activeIndex = -1;
    else if (index < m_activeIndex) --m_activeIndex;
    else if (index == m_activeIndex) m_activeIndex = std::min(index, int(m_documents.size()) - 1);
    emit countChanged();
    emit activeDocumentChanged();
    emit activeTextChanged();
    emit activeStateChanged();
    if (m_activeIndex >= 0) emit documentActivated();
    schedulePersist();
    return true;
}

void DocumentManager::closeOthers(int keepIndex)
{
    if (keepIndex < 0 || keepIndex >= m_documents.size() || m_documents.size() <= 1) {
        return;
    }
    const bool keepIsDiff = m_documents.at(keepIndex).isDiff;
    const QString keepPath = m_documents.at(keepIndex).path;
    const auto cleanupRow = [this, keepIsDiff, &keepPath](int row) {
        const Document &doc = m_documents.at(row);
        markDocumentLoading(doc.id, false);
        if (!doc.isDiff && (keepIsDiff || doc.path != keepPath) && m_watcher.files().contains(doc.path)) {
            m_watcher.removePath(doc.path);
        }
    };
    if (keepIndex + 1 < m_documents.size()) {
        for (int row = keepIndex + 1; row < m_documents.size(); ++row) {
            cleanupRow(row);
        }
        beginRemoveRows({}, keepIndex + 1, int(m_documents.size()) - 1);
        m_documents.erase(m_documents.begin() + keepIndex + 1, m_documents.end());
        endRemoveRows();
    }
    if (keepIndex > 0) {
        for (int row = 0; row < keepIndex; ++row) {
            cleanupRow(row);
        }
        beginRemoveRows({}, 0, keepIndex - 1);
        m_documents.erase(m_documents.begin(), m_documents.begin() + keepIndex);
        endRemoveRows();
    }
    m_activeIndex = 0;
    emit countChanged();
    emit activeDocumentChanged();
    emit activeTextChanged();
    emit activeStateChanged();
    emit documentActivated();
    schedulePersist();
}

void DocumentManager::closeAll()
{
    if (m_documents.isEmpty()) {
        return;
    }
    for (const Document &doc : m_documents) {
        markDocumentLoading(doc.id, false);
        if (!doc.isDiff && m_watcher.files().contains(doc.path)) {
            m_watcher.removePath(doc.path);
        }
    }
    beginRemoveRows({}, 0, int(m_documents.size()) - 1);
    m_documents.clear();
    endRemoveRows();
    m_activeIndex = -1;
    emit countChanged();
    emit activeDocumentChanged();
    emit activeTextChanged();
    emit activeStateChanged();
    schedulePersist();
}

void DocumentManager::updatePath(const QString &oldPath, const QString &newPath) {
    const QString oldNormalized = normalizedPath(oldPath);
    const QString newNormalized = normalizedPath(newPath);
    bool changed = false;
    for (int row = 0; row < m_documents.size(); ++row) {
        if (m_documents.at(row).isDiff) continue;
        const QString current = m_documents.at(row).path;
        if (QString::compare(current, oldNormalized, Qt::CaseInsensitive) != 0 &&
            !current.startsWith(oldNormalized + QLatin1Char('/'), Qt::CaseInsensitive)) continue;
        m_watcher.removePath(current);
        const QString tail = current.mid(oldNormalized.size());
        m_documents[row].path = QDir::cleanPath(newNormalized + tail);
        m_documents[row].name = QFileInfo(m_documents[row].path).fileName();
        m_documents[row].markdown = isMarkdownPath(m_documents[row].path);
        watchPath(m_documents[row].path);
        notifyDocument(row);
        changed = true;
    }
    if (!changed) return;
    emit activeDocumentChanged();
    schedulePersist();
}

void DocumentManager::markPathDeleted(const QString &path) {
    const QString normalized = normalizedPath(path);
    for (int i = 0; i < m_documents.size(); ++i) {
        if (m_documents.at(i).isDiff) continue;
        if (QString::compare(m_documents.at(i).path, normalized, Qt::CaseInsensitive) == 0 ||
            m_documents.at(i).path.startsWith(normalized + QLatin1Char('/'), Qt::CaseInsensitive)) {
            m_documents[i].missing = true;
            notifyDocument(i, {MissingRole});
            if (i == m_activeIndex) emit activeDocumentChanged();
        }
    }
    schedulePersist();
}

void DocumentManager::refreshPath(const QString &path) {
    const QString normalized = normalizedPath(path);
    QStringList affected;
    for (const auto &document : m_documents) {
        if (document.isDiff) continue;
        if (QString::compare(document.path, normalized, Qt::CaseInsensitive) == 0 ||
            document.path.startsWith(normalized + QLatin1Char('/'), Qt::CaseInsensitive)) {
            affected.push_back(document.path);
        }
    }
    for (const QString &documentPath : affected) handleExternalChange(documentPath);
}
