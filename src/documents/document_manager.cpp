#include "documents/document_manager.h"

#include "core/core_constants.h"
#include "documents/editor_controller.h"

#include <QByteArrayView>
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
#include <QThread>
#include <QUuid>
#include <QtConcurrent>

#include <algorithm>

namespace {
constexpr qint64 kMaximumTextBytes = 8 * 1024 * 1024;
constexpr qint64 kProgressReportBytes = 1024 * 1024;
constexpr qint64 kReadChunkBytes = 256 * 1024;
constexpr int kPersistDelayMs = 250;
constexpr int kExternalChangeSettleMs = 80;
constexpr int kSaveCommitAttempts = 3;
constexpr unsigned long kSaveRetryDelayMs = 15;
constexpr char kUtf8Bom[3] = {'\xEF', '\xBB', '\xBF'};
constexpr qint64 kUtf8BomSize = 3;
constexpr char kCrlfBytes[2] = {'\r', '\n'};
constexpr qint64 kCrlfSize = 2;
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
            handleExternalChange(path, true);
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
    materializeBoundEditorText();
    disconnect(m_boundMutatedConn);
    disconnect(m_boundCursorConn);
    m_boundEditor.clear();
    m_boundDocumentId = 0;
    const auto pending = m_pendingWrites.values();
    m_pendingWrites.clear();
    for (QFuture<WriteResult> future : pending) {
        future.waitForFinished();
    }
    flushPendingSavesSync();
    flush();
    if (!m_connectionName.isEmpty()) {
        {
            auto db = QSqlDatabase::database(m_connectionName, false);
            if (db.isValid()) db.close();
        }
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

void DocumentManager::flushPendingSavesSync()
{
    for (Document &doc : m_documents) {
        if (doc.isDiff || doc.loadState != LoadState::Ready || !doc.pendingSave || doc.path.isEmpty()) {
            continue;
        }
        doc.pendingSave = false;
        const WriteResult result = writeTextFile(doc.path, doc.text, doc.utf8Bom, doc.crlf);
        if (result.ok) {
            doc.diskText = doc.text;
            doc.diskMtime = result.mtime;
            doc.diskSize = result.size;
            doc.modified = false;
            doc.persistDirty = true;
        }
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
    pragma.exec(QStringLiteral("pragma synchronous=NORMAL"));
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
QString DocumentManager::activeText() const
{
    return textAt(m_activeIndex);
}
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
    if (index < 0 || index >= m_documents.size()) return {};
    const Document &document = m_documents.at(index);
    if (document.editorTextDirty && m_boundEditor && m_boundDocumentId == document.id) {
        return m_boundEditor->text();
    }
    return document.text;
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
    const qsizetype firstCr = text.indexOf(QLatin1Char('\r'));
    if (firstCr < 0) return;
    QString out;
    out.reserve(text.size());
    out.append(QStringView(text).left(firstCr));
    const QChar *data = text.constData();
    const qsizetype len = text.size();
    for (qsizetype i = firstCr; i < len; ++i) {
        if (data[i] == QLatin1Char('\r')) {
            out.append(QLatin1Char('\n'));
            if (i + 1 < len && data[i + 1] == QLatin1Char('\n')) ++i;
        } else {
            out.append(data[i]);
        }
    }
    text = std::move(out);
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
    document.diskSize = read.size;
    document.pendingExternalMtime = 0;
    document.utf8Bom = read.bom;
    document.crlf = read.crlf;
    document.modified = false;
    document.externalConflict = false;
    document.loadState = LoadState::Ready;
    document.editorTextDirty = false;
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
        const QByteArray chunk = file.read(kReadChunkBytes);
        if (chunk.isEmpty()) {
            if (file.error() != QFile::NoError) {
                result.error = file.errorString();
                return result;
            }
            break;
        }
        if (qint64(bytes.size()) + qint64(chunk.size()) > kMaximumTextBytes) {
            result.error = tr("File is larger than 8 MiB: %1").arg(info.fileName());
            return result;
        }
        bytes.append(chunk);
    }
    if (bytes.contains('\0')) { result.error = tr("Binary files cannot be opened: %1").arg(info.fileName()); return result; }
    result.bom = bytes.startsWith(QByteArrayView(kUtf8Bom, kUtf8BomSize));
    if (result.bom) bytes.remove(0, kUtf8BomSize);
    result.crlf = bytes.contains("\r\n");
    QStringDecoder decoder(QStringDecoder::Utf8);
    result.text = decoder.decode(bytes);
    if (decoder.hasError()) { result.text.clear(); result.error = tr("File is not valid UTF-8: %1").arg(info.fileName()); return result; }
    normalizeLineEndings(result.text);
    result.ok = true;
    result.mtime = info.lastModified().toMSecsSinceEpoch();
    result.size = info.size();
    return result;
}

DocumentManager::WriteResult DocumentManager::writeTextFile(const QString &path, const QString &text, bool utf8Bom,
                                                            bool crlf)
{
    WriteResult result;
    const QByteArray utf8 = text.toUtf8();
    for (int attempt = 0; attempt < kSaveCommitAttempts; ++attempt) {
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            result.error = file.errorString();
            return result;
        }
        if (utf8Bom && file.write(kUtf8Bom, kUtf8BomSize) != kUtf8BomSize) {
            file.cancelWriting();
            result.error = file.errorString();
            return result;
        }
        if (!crlf) {
            if (file.write(utf8) != utf8.size()) {
                file.cancelWriting();
                result.error = file.errorString();
                return result;
            }
        } else {
            qsizetype pos = 0;
            while (pos < utf8.size()) {
                const qsizetype nl = utf8.indexOf('\n', pos);
                const qsizetype chunkLen = (nl < 0) ? (utf8.size() - pos) : (nl - pos);
                if (chunkLen > 0 && file.write(utf8.constData() + pos, chunkLen) != chunkLen) {
                    file.cancelWriting();
                    result.error = file.errorString();
                    return result;
                }
                if (nl < 0) break;
                if (file.write(kCrlfBytes, kCrlfSize) != kCrlfSize) {
                    file.cancelWriting();
                    result.error = file.errorString();
                    return result;
                }
                pos = nl + 1;
            }
        }
        if (file.commit()) {
            const QFileInfo savedInfo(path);
            result.ok = true;
            result.mtime = savedInfo.lastModified().toMSecsSinceEpoch();
            result.size = savedInfo.size();
            return result;
        }
        result.error = file.errorString();
        if (attempt + 1 >= kSaveCommitAttempts || file.error() != QFileDevice::RenameError) {
            return result;
        }
        QThread::msleep(kSaveRetryDelayMs * static_cast<unsigned long>(attempt + 1));
    }
    return result;
}

void DocumentManager::readDocumentAsync(qulonglong documentId, const QString &path, const QString &title,
                                        std::function<void(int, const ReadResult &)> apply, bool cancelOnExternalChange)
{
    beginLoading(title);
    markDocumentLoading(documentId, true);
    // Drop stale async read if an external change superseded it.
    const quint64 generation = m_externalChangeGenerations.value(normalizedPath(path));
    auto *watcher = new QFutureWatcher<ReadResult>(this);
    connect(watcher, &QFutureWatcher<ReadResult>::finished, this,
            [this, watcher, documentId, path, generation, cancelOnExternalChange, apply = std::move(apply)]() {
                const ReadResult read = watcher->result();
                watcher->deleteLater();
                int row = -1;
                for (int i = 0; i < m_documents.size(); ++i) {
                    if (m_documents.at(i).id == documentId) {
                        row = i;
                        break;
                    }
                }
                if (cancelOnExternalChange && m_externalChangeGenerations.value(normalizedPath(path)) != generation) {
                    row = -1;
                }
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

int DocumentManager::rowForDocumentId(qulonglong id) const
{
    if (id == 0) return -1;
    if (m_activeIndex >= 0 && m_activeIndex < m_documents.size() && m_documents.at(m_activeIndex).id == id) {
        return m_activeIndex;
    }
    for (int i = 0; i < m_documents.size(); ++i) {
        if (m_documents.at(i).id == id) return i;
    }
    return -1;
}

void DocumentManager::materializeBoundEditorText(int index)
{
    if (!m_boundEditor || m_boundDocumentId == 0) return;
    const int row = (index >= 0 && index < m_documents.size() && m_documents.at(index).id == m_boundDocumentId)
        ? index
        : rowForDocumentId(m_boundDocumentId);
    if (row < 0) return;
    Document &doc = m_documents[row];
    if (!doc.editorTextDirty) return;
    doc.text = m_boundEditor->text();
    doc.editorTextDirty = false;
}

void DocumentManager::syncBoundEditorAfterDiskRead(int row)
{
    if (row < 0 || row >= m_documents.size() || !m_boundEditor) return;
    const Document &document = m_documents.at(row);
    if (m_boundDocumentId != document.id) return;
    ++m_bindingEpoch;
    m_syncingBoundEditor = true;
    m_boundEditor->loadDocument(document.text, document.cursor, document.id, document.contentRevision,
                                !document.modified);
    m_syncingBoundEditor = false;
}

void DocumentManager::applyPendingOpenLocation(Document &document)
{
    const auto location = m_pendingOpenLocations.take(normalizedPath(document.path));
    if (location.first <= 0) return;
    int position = 0;
    for (int line = 1; line < location.first; ++line) {
        const int next = document.text.indexOf(QLatin1Char('\n'), position);
        if (next < 0) {
            position = document.text.size();
            break;
        }
        position = next + 1;
    }
    const int lineEnd = document.text.indexOf(QLatin1Char('\n'), position);
    document.cursor =
        std::min(lineEnd < 0 ? int(document.text.size()) : lineEnd, position + std::max(0, location.second - 1));
}

bool DocumentManager::openFile(const QString &path) {
    const QString normalized = normalizedPath(path);
    const int existing = indexForPath(normalized);
    if (existing >= 0) {
        if (!loadingAt(existing)) {
            handleExternalChange(m_documents.at(existing).path);
        }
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
        document.loadState = LoadState::LoadingInitial;
        document.persistDirty = true;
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
            opened.persistDirty = true;
            applyPendingOpenLocation(opened);
            watchPath(normalized);
            syncBoundEditorAfterDiskRead(row);
            // Emit activeDocumentChanged once text arrives so preview rebuilds.
            if (row == m_activeIndex) {
                emit activeTextChanged();
                emit activeDocumentChanged();
            }
            schedulePersist(false);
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
    document.persistDirty = true;
    m_documents.push_back(document);
    endInsertRows();
    emit countChanged();
    watchPath(normalized);
    activate(row);
    schedulePersist(false);
    return true;
}

bool DocumentManager::openFileAt(const QString &path, int oneBasedLine, int oneBasedColumn) {
    const QString normalized = normalizedPath(path);
    const int existing = indexForPath(normalized);
    if ((existing < 0 && QFileInfo(normalized).size() >= kProgressReportBytes)
        || (existing >= 0 && loadingAt(existing))) {
        m_pendingOpenLocations.insert(normalized, {std::max(1, oneBasedLine), std::max(1, oneBasedColumn)});
        if (existing >= 0) {
            activate(existing);
            return true;
        }
        if (!openFile(normalized)) {
            m_pendingOpenLocations.remove(normalized);
            return false;
        }
        return true;
    }
    if (!openFile(path)) return false;
    materializeBoundEditorText(m_activeIndex);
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
    if (document->cursor != position) {
        document->cursor = position;
        document->persistDirty = true;
        schedulePersist(true);
    }
    if (m_boundEditor && m_boundDocumentId == document->id) {
        m_syncingBoundEditor = true;
        m_boundEditor->setCursorOffset(position, false);
        m_syncingBoundEditor = false;
    }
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
    materializeBoundEditorText(m_activeIndex);
    if (m_activeIndex >= 0 && m_activeIndex < m_documents.size() && !m_documents.at(m_activeIndex).isDiff) {
        m_documents[m_activeIndex].persistDirty = true;
    }
    m_activeIndex = index;
    if (!m_documents.at(m_activeIndex).isDiff) {
        m_documents[m_activeIndex].persistDirty = true;
    }
    emit activeDocumentChanged();
    emit activeTextChanged();
    emit activeStateChanged();
    emit documentActivated();
    schedulePersist(false);
}

void DocumentManager::setDocumentCursor(int index, int position) {
    if (index < 0 || index >= m_documents.size()) return;
    Document &document = m_documents[index];
    if (document.isDiff) return;
    const int maxLen = (document.editorTextDirty && m_boundEditor && m_boundDocumentId == document.id)
        ? m_boundEditor->totalLength()
        : int(document.text.size());
    const int clamped = std::clamp(position, 0, maxLen);
    if (document.cursor == clamped) return;
    document.cursor = clamped;
    document.persistDirty = true;
    schedulePersist(true);
}

void DocumentManager::bindEditor(int index, EditorController *editor)
{
    if (!editor || index < 0 || index >= m_documents.size() || m_documents.at(index).isDiff) {
        unbindEditor(editor);
        return;
    }
    Document &document = m_documents[index];
    if (m_boundEditor == editor && m_boundDocumentId == document.id && editor->hasDocument()
        && editor->documentId() == document.id && editor->documentRevision() == document.contentRevision) {
        return;
    }
    if (m_boundEditor && (m_boundEditor != editor || m_boundDocumentId != document.id)) {
        materializeBoundEditorText();
        m_boundEditor->clearDocumentIdentity();
    }
    disconnect(m_boundMutatedConn);
    disconnect(m_boundCursorConn);
    m_boundEditor = editor;
    m_boundDocumentId = document.id;
    ++m_bindingEpoch;
    document.editorTextDirty = false;

    m_syncingBoundEditor = true;
    editor->loadDocument(document.text, document.cursor, document.id, document.contentRevision, !document.modified);
    m_syncingBoundEditor = false;

    m_boundMutatedConn =
        connect(editor, &EditorController::documentMutated, this, &DocumentManager::handleBoundEditorMutated);
    m_boundCursorConn =
        connect(editor, &EditorController::cursorInfoChanged, this, &DocumentManager::handleBoundEditorCursorChanged);
}

void DocumentManager::unbindEditor(EditorController *editor)
{
    if (editor && editor != m_boundEditor) return;
    materializeBoundEditorText();
    if (m_boundEditor) {
        m_boundEditor->clearDocumentIdentity();
    }
    disconnect(m_boundMutatedConn);
    disconnect(m_boundCursorConn);
    m_boundEditor.clear();
    m_boundDocumentId = 0;
    ++m_bindingEpoch;
}

void DocumentManager::syncBoundEditor(EditorController *editor)
{
    if (!editor || editor != m_boundEditor || m_boundDocumentId == 0) return;
    const int row = rowForDocumentId(m_boundDocumentId);
    if (row < 0 || !m_documents.at(row).editorTextDirty) return;
    materializeBoundEditorText(row);
    if (row == m_activeIndex) {
        emit activeTextChanged();
    }
}

void DocumentManager::handleBoundEditorMutated(int cursorOffset)
{
    if (m_syncingBoundEditor || !m_boundEditor || m_boundDocumentId == 0) return;
    const int row = rowForDocumentId(m_boundDocumentId);
    if (row < 0) return;
    Document &document = m_documents[row];
    if (document.isDiff) return;

    document.editorTextDirty = true;
    const int clampedCursor = std::clamp(cursorOffset, 0, m_boundEditor->totalLength());
    const bool cursorChanged = (document.cursor != clampedCursor);
    document.cursor = clampedCursor;

    const bool prevModified = document.modified;
    const bool prevConflict = document.externalConflict;
    bool metadataChanged = false;
    if (document.externalConflict && m_boundEditor->buffer().equalsText(document.pendingExternalText)) {
        document.diskText = document.pendingExternalText;
        document.diskMtime = document.pendingExternalMtime;
        document.utf8Bom = document.pendingExternalBom;
        document.crlf = document.pendingExternalCrlf;
        document.pendingExternalText.clear();
        document.pendingExternalMtime = 0;
        document.externalConflict = false;
        m_boundEditor->markClean();
        metadataChanged = true;
    }

    if (m_boundEditor->isClean()) {
        document.modified = false;
    } else {
        document.modified = !m_boundEditor->buffer().equalsText(document.diskText);
    }

    QVector<int> roles;
    if (document.modified != prevModified) roles.push_back(ModifiedRole);
    if (document.externalConflict != prevConflict) roles.push_back(ConflictRole);
    if (!roles.isEmpty()) notifyDocument(row, roles);
    if (row == m_activeIndex && !roles.isEmpty()) {
        emit activeStateChanged();
    }

    if (metadataChanged) {
        document.persistDirty = true;
        schedulePersist(false);
    } else if (cursorChanged) {
        document.persistDirty = true;
        schedulePersist(true);
    }
}

void DocumentManager::handleBoundEditorCursorChanged()
{
    if (m_syncingBoundEditor || !m_boundEditor || m_boundDocumentId == 0) return;
    const int row = rowForDocumentId(m_boundDocumentId);
    if (row < 0) return;
    Document &document = m_documents[row];
    if (document.isDiff) return;
    const int clampedCursor = std::clamp(m_boundEditor->cursorOffset(), 0, m_boundEditor->totalLength());
    if (document.cursor == clampedCursor) return;
    document.cursor = clampedCursor;
    document.persistDirty = true;
    schedulePersist(true);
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

    const bool textChanged = document.editorTextDirty || (document.text != normalized);
    document.editorTextDirty = false;
    if (textChanged) {
        document.text = normalized;
    }
    const int prevCursor = document.cursor;
    if (cursorPosition >= 0) {
        document.cursor = std::clamp(cursorPosition, 0, int(document.text.size()));
    } else {
        document.cursor = std::clamp(document.cursor, 0, int(document.text.size()));
    }

    const bool prevModified = document.modified;
    const bool prevConflict = document.externalConflict;
    bool metadataChanged = false;
    if (document.externalConflict && document.text == document.pendingExternalText) {
        document.diskText = document.pendingExternalText;
        document.diskMtime = document.pendingExternalMtime;
        document.utf8Bom = document.pendingExternalBom;
        document.crlf = document.pendingExternalCrlf;
        document.pendingExternalText.clear();
        document.pendingExternalMtime = 0;
        document.externalConflict = false;
        metadataChanged = true;
    }
    document.modified = (document.text != document.diskText);

    if (m_boundEditor && m_boundDocumentId == document.id) {
        if (textChanged) {
            ++m_bindingEpoch;
            m_syncingBoundEditor = true;
            m_boundEditor->loadDocument(document.text, document.cursor, document.id, document.contentRevision,
                                        !document.modified);
            m_syncingBoundEditor = false;
        } else if (cursorPosition >= 0) {
            m_syncingBoundEditor = true;
            m_boundEditor->setCursorOffset(document.cursor, false);
            m_syncingBoundEditor = false;
        }
    }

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
    if (metadataChanged) {
        document.persistDirty = true;
        schedulePersist(false);
    } else if (document.cursor != prevCursor) {
        document.persistDirty = true;
        schedulePersist(true);
    }
}

bool DocumentManager::saveDocument(int index)
{
    if (index < 0 || index >= m_documents.size()) {
        return false;
    }
    Document &document = m_documents[index];
    if (document.isDiff || document.path.isEmpty() || document.loadState != LoadState::Ready) {
        return false;
    }
    if (document.saveInFlight) {
        document.pendingSave = true;
        document.pendingReload = false;
        return true;
    }

    materializeBoundEditorText(index);
    const qulonglong documentId = document.id;
    const quint64 generation = ++document.saveGeneration;
    ++document.reloadGeneration;
    quint64 savedBufferStateId = 0;
    quint64 savedBindingEpoch = 0;
    if (m_boundEditor && m_boundDocumentId == documentId) {
        m_boundEditor->breakUndoCoalescing();
        savedBufferStateId = m_boundEditor->bufferStateId();
        savedBindingEpoch = m_bindingEpoch;
    }
    const QString path = document.path;
    const QString name = document.name;
    const QString text = document.text;
    const bool utf8Bom = document.utf8Bom;
    const bool crlf = document.crlf;
    const quint64 writeToken = m_nextWriteToken++;

    document.saveInFlight = true;
    document.inFlightSaveGeneration = generation;
    document.pendingSave = false;
    document.pendingReload = false;
    document.suppressedExternalChange = false;
    ++m_externalChangeGenerations[normalizedPath(path)];

    auto *watcher = new QFutureWatcher<WriteResult>(this);
    connect(watcher, &QFutureWatcher<WriteResult>::finished, this,
            [this, watcher, writeToken, documentId, generation, savedBufferStateId, savedBindingEpoch, name, text]() {
                const WriteResult result = watcher->result();
                watcher->deleteLater();
                m_pendingWrites.remove(writeToken);

                const int row = rowForDocumentId(documentId);
                if (row < 0) {
                    if (!result.ok) {
                        emit errorOccurred(tr("Could not save %1: %2").arg(name, result.error));
                    }
                    emit saveFinished(-1, result.ok);
                    return;
                }
                Document &doc = m_documents[row];
                if (doc.inFlightSaveGeneration == generation) {
                    doc.saveInFlight = false;
                    doc.inFlightSaveGeneration = 0;
                }
                if (doc.saveGeneration != generation) {
                    const bool triggerReload = doc.pendingReload;
                    const bool triggerSave = doc.pendingSave;
                    const bool triggerExternal = doc.suppressedExternalChange;
                    doc.pendingReload = false;
                    doc.pendingSave = false;
                    doc.suppressedExternalChange = false;
                    rewatchPath(doc.path);
                    if (triggerReload) {
                        reloadFromDisk(row);
                    } else if (triggerSave) {
                        saveDocument(row);
                    } else if (triggerExternal) {
                        handleExternalChange(doc.path);
                    }
                    return;
                }
                const bool triggerFollowUp = doc.pendingSave;
                const bool triggerReload = doc.pendingReload;
                const bool triggerExternal = doc.suppressedExternalChange;
                doc.pendingSave = false;
                doc.pendingReload = false;
                doc.suppressedExternalChange = false;

                if (!result.ok) {
                    rewatchPath(doc.path);
                    emit errorOccurred(tr("Could not save %1: %2").arg(doc.name, result.error));
                    emit saveFinished(row, false);
                    if (triggerReload) {
                        reloadFromDisk(row);
                    } else if (triggerExternal) {
                        handleExternalChange(doc.path);
                    }
                    return;
                }

                doc.diskText = text;
                doc.pendingExternalText.clear();
                doc.pendingExternalMtime = 0;
                doc.diskMtime = result.mtime;
                doc.diskSize = result.size;
                doc.lastSelfSaveTimer.restart();
                doc.missing = false;
                doc.externalConflict = false;
                if (m_boundEditor && m_boundDocumentId == doc.id) {
                    if (savedBufferStateId != 0 && savedBindingEpoch == m_bindingEpoch) {
                        m_boundEditor->setCleanStateId(savedBufferStateId);
                    }
                    if (m_boundEditor->isClean()) {
                        doc.modified = false;
                    } else if (m_boundEditor->buffer().equalsText(doc.diskText)) {
                        m_boundEditor->markClean();
                        doc.modified = false;
                    } else {
                        if (savedBufferStateId == 0 || savedBindingEpoch != m_bindingEpoch) {
                            m_boundEditor->invalidateCleanState();
                        }
                        doc.modified = true;
                    }
                } else {
                    doc.modified = (doc.text != doc.diskText);
                }
                doc.persistDirty = true;
                rewatchPath(doc.path);

                notifyDocument(row, {MissingRole, ModifiedRole, ConflictRole});
                if (row == m_activeIndex) {
                    emit activeStateChanged();
                    emit activeDocumentChanged();
                }
                schedulePersist(false);
                emit saveFinished(row, true);

                if (triggerReload) {
                    reloadFromDisk(row);
                } else if (triggerFollowUp) {
                    saveDocument(row);
                } else if (triggerExternal) {
                    const QFileInfo currentInfo(doc.path);
                    if (!currentInfo.exists() || currentInfo.lastModified().toMSecsSinceEpoch() != result.mtime
                        || currentInfo.size() != result.size) {
                        handleExternalChange(doc.path);
                    }
                }
            });

    QFuture<WriteResult> future =
        QtConcurrent::run([path, text, utf8Bom, crlf]() { return writeTextFile(path, text, utf8Bom, crlf); });
    m_pendingWrites.insert(writeToken, future);
    watcher->setFuture(future);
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
    if (m_boundEditor && m_boundDocumentId == document.id) {
        document.modified = !m_boundEditor->buffer().equalsText(document.diskText);
        if (!document.modified) {
            document.text = document.diskText;
            document.editorTextDirty = false;
            m_boundEditor->markClean();
        } else {
            m_boundEditor->invalidateCleanState();
        }
    } else {
        document.modified = (document.text != document.diskText);
    }
    document.persistDirty = true;

    notifyDocument(index, {ModifiedRole, ConflictRole});
    if (index == m_activeIndex) {
        emit activeStateChanged();
        emit activeDocumentChanged();
    }
    schedulePersist(false);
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
    if (document.saveInFlight) {
        ++document.saveGeneration;
        document.pendingSave = false;
        document.pendingReload = true;
        return true;
    }
    ++document.saveGeneration;
    document.pendingSave = false;
    document.pendingReload = false;
    const qulonglong documentId = document.id;
    const quint64 reloadGen = ++document.reloadGeneration;
    const QString path = document.path;
    const QString title = tr("Refreshing %1").arg(document.name);
    ++m_externalChangeGenerations[normalizedPath(path)];

    readDocumentAsync(
        documentId, path, title,
        [this, reloadGen](int row, const ReadResult &read) {
            if (row < 0) {
                emit reloadFinished(-1, false);
                return;
            }
            Document &reloaded = m_documents[row];
            if (reloaded.reloadGeneration != reloadGen) {
                return;
            }
            if (!read.ok) {
                reloaded.missing = !QFileInfo::exists(reloaded.path);
                notifyDocument(row, {MissingRole});
                if (row == m_activeIndex) {
                    emit activeDocumentChanged();
                }
                emit errorOccurred(read.error);
                emit reloadFinished(row, false);
                return;
            }
            applyRead(reloaded, read);
            reloaded.missing = false;
            reloaded.cursor = std::clamp(reloaded.cursor, 0, int(reloaded.text.size()));
            reloaded.persistDirty = true;
            ++m_externalChangeGenerations[normalizedPath(reloaded.path)];
            rewatchPath(reloaded.path);
            syncBoundEditorAfterDiskRead(row);
            notifyDocument(row, {MissingRole, ModifiedRole, ConflictRole});
            if (row == m_activeIndex) {
                emit activeStateChanged();
                emit activeTextChanged();
                emit activeDocumentChanged();
            }
            schedulePersist(false);
            emit reloadFinished(row, true);
        },
        false);
    return true;
}

bool DocumentManager::closeDocument(int index) {
    if (index < 0 || index >= m_documents.size()) return false;
    const bool isDiff = m_documents.at(index).isDiff;
    const QString path = m_documents.at(index).path;
    const qulonglong documentId = m_documents.at(index).id;
    if (m_boundDocumentId == documentId) {
        if (m_boundEditor) {
            m_boundEditor->clearDocumentIdentity();
        }
        disconnect(m_boundMutatedConn);
        disconnect(m_boundCursorConn);
        m_boundEditor.clear();
        m_boundDocumentId = 0;
        ++m_bindingEpoch;
    } else if (index == m_activeIndex) {
        materializeBoundEditorText(m_activeIndex);
    }
    markDocumentLoading(documentId, false);
    beginRemoveRows({}, index, index);
    m_documents.removeAt(index);
    endRemoveRows();
    if (!isDiff) {
        m_tabsPruneNeeded = true;
        if (indexForPath(path) < 0) unwatchPath(path);
        for (int i = index; i < m_documents.size(); ++i) {
            if (!m_documents.at(i).isDiff) m_documents[i].persistDirty = true;
        }
    }
    if (m_documents.isEmpty()) m_activeIndex = -1;
    else if (index < m_activeIndex) --m_activeIndex;
    else if (index == m_activeIndex) m_activeIndex = std::min(index, int(m_documents.size()) - 1);
    if (m_activeIndex >= 0 && !m_documents.at(m_activeIndex).isDiff) {
        m_documents[m_activeIndex].persistDirty = true;
    }
    emit countChanged();
    emit activeDocumentChanged();
    emit activeTextChanged();
    emit activeStateChanged();
    if (m_activeIndex >= 0) emit documentActivated();
    schedulePersist(false);
    return true;
}

void DocumentManager::closeOthers(int keepIndex)
{
    if (keepIndex < 0 || keepIndex >= m_documents.size() || m_documents.size() <= 1) {
        return;
    }
    const qulonglong keepId = m_documents.at(keepIndex).id;
    const bool keepIsDiff = m_documents.at(keepIndex).isDiff;
    const QString keepPath = m_documents.at(keepIndex).path;
    if (m_boundDocumentId != 0 && m_boundDocumentId != keepId) {
        if (m_boundEditor) {
            m_boundEditor->clearDocumentIdentity();
        }
        disconnect(m_boundMutatedConn);
        disconnect(m_boundCursorConn);
        m_boundEditor.clear();
        m_boundDocumentId = 0;
        ++m_bindingEpoch;
    }
    const auto cleanupRow = [this, keepIsDiff, &keepPath](int row) {
        const Document &doc = m_documents.at(row);
        markDocumentLoading(doc.id, false);
        if (!doc.isDiff) {
            m_tabsPruneNeeded = true;
            if (keepIsDiff || doc.path != keepPath) {
                unwatchPath(doc.path);
            }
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
    if (!m_documents.isEmpty() && !m_documents.at(0).isDiff) {
        m_documents[0].persistDirty = true;
    }
    emit countChanged();
    emit activeDocumentChanged();
    emit activeTextChanged();
    emit activeStateChanged();
    emit documentActivated();
    schedulePersist(false);
}

void DocumentManager::closeAll()
{
    if (m_documents.isEmpty()) {
        return;
    }
    if (m_boundEditor) {
        m_boundEditor->clearDocumentIdentity();
    }
    disconnect(m_boundMutatedConn);
    disconnect(m_boundCursorConn);
    m_boundEditor.clear();
    m_boundDocumentId = 0;
    ++m_bindingEpoch;
    for (const Document &doc : m_documents) {
        markDocumentLoading(doc.id, false);
        if (!doc.isDiff) {
            m_tabsPruneNeeded = true;
        }
    }
    const QStringList watched = m_watcher.files();
    if (!watched.isEmpty()) {
        m_watcher.removePaths(watched);
    }
    m_watchedPaths.clear();
    beginRemoveRows({}, 0, int(m_documents.size()) - 1);
    m_documents.clear();
    endRemoveRows();
    m_activeIndex = -1;
    emit countChanged();
    emit activeDocumentChanged();
    emit activeTextChanged();
    emit activeStateChanged();
    schedulePersist(false);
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
        unwatchPath(current);
        ++m_externalChangeGenerations[normalizedPath(current)];
        const QString tail = current.mid(oldNormalized.size());
        Document &doc = m_documents[row];
        ++doc.saveGeneration;
        ++doc.reloadGeneration;
        doc.pendingSave = false;
        doc.pendingReload = false;
        doc.suppressedExternalChange = false;
        doc.path = QDir::cleanPath(newNormalized + tail);
        doc.name = QFileInfo(doc.path).fileName();
        doc.markdown = isMarkdownPath(doc.path);
        doc.persistDirty = true;
        m_tabsPruneNeeded = true;
        watchPath(doc.path);
        notifyDocument(row);
        changed = true;
    }
    if (!changed) return;
    emit activeDocumentChanged();
    schedulePersist(false);
}

void DocumentManager::markPathDeleted(const QString &path) {
    const QString normalized = normalizedPath(path);
    for (int i = 0; i < m_documents.size(); ++i) {
        if (m_documents.at(i).isDiff) continue;
        if (QString::compare(m_documents.at(i).path, normalized, Qt::CaseInsensitive) == 0 ||
            m_documents.at(i).path.startsWith(normalized + QLatin1Char('/'), Qt::CaseInsensitive)) {
            unwatchPath(m_documents.at(i).path);
            m_documents[i].missing = true;
            notifyDocument(i, {MissingRole});
            if (i == m_activeIndex) emit activeDocumentChanged();
        }
    }
    schedulePersist(false);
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
