#include "documents/document_manager.h"

#include "documents/editor_controller.h"

#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QtConcurrent>

namespace {
constexpr qint64 kAsyncRefreshBytes = 1024 * 1024;
constexpr qint64 kSelfSaveSuppressMs = 500;
}

void DocumentManager::watchPath(const QString &path)
{
    if (path.isEmpty()) return;
    if (m_watcher.files().contains(path)) {
        m_watchedPaths.insert(path);
        return;
    }
    m_watchedPaths.remove(path);
    if (!QFileInfo::exists(path)) return;
    if (m_watcher.addPath(path)) {
        m_watchedPaths.insert(path);
    }
}

void DocumentManager::unwatchPath(const QString &path)
{
    m_watchedPaths.remove(path);
    if (!path.isEmpty() && m_watcher.files().contains(path)) {
        m_watcher.removePath(path);
    }
}

void DocumentManager::rewatchPath(const QString &path)
{
    if (path.isEmpty()) return;
    unwatchPath(path);
    watchPath(path);
}

void DocumentManager::handleExternalChange(const QString &path, bool fromWatcher)
{
    const int row = indexForPath(path);
    if (row < 0) return;
    Document &doc = m_documents[row];
    if (doc.saveInFlight) {
        doc.suppressedExternalChange = true;
        return;
    }
    const QString documentPath = doc.path;
    const qulonglong documentId = doc.id;
    if (fromWatcher && doc.lastSelfSaveTimer.isValid() && doc.lastSelfSaveTimer.elapsed() <= kSelfSaveSuppressMs) {
        const QFileInfo info(documentPath);
        if (info.exists() && info.lastModified().toMSecsSinceEpoch() == doc.diskMtime
            && (doc.diskSize < 0 || info.size() == doc.diskSize)) {
            rewatchPath(documentPath);
            return;
        }
    }
    if (QFileInfo(documentPath).size() >= kAsyncRefreshBytes) {
        beginLoading(tr("Refreshing %1").arg(doc.name));
        markDocumentLoading(documentId, true);
        const quint64 generation = m_externalChangeGenerations.value(normalizedPath(documentPath));
        auto *watcher = new QFutureWatcher<ReadResult>(this);
        connect(watcher, &QFutureWatcher<ReadResult>::finished, this,
                [this, watcher, documentPath, documentId, generation]() {
                    const ReadResult read = watcher->result();
                    watcher->deleteLater();
                    markDocumentLoading(documentId, false);
                    endLoading();
                    // Superseded by a newer external change or reload.
                    if (m_externalChangeGenerations.value(normalizedPath(documentPath)) != generation) {
                        return;
                    }
                    const int current = indexForPath(documentPath);
                    if (current < 0 || m_documents.at(current).id != documentId
                        || m_documents.at(current).saveInFlight) {
                        return;
                    }
                    applyExternalRead(documentPath, read);
                });
        watcher->setFuture(QtConcurrent::run([documentPath]() { return readTextFile(documentPath); }));
        return;
    }
    const ReadResult read = readTextFile(documentPath);
    applyExternalRead(path, read);
}

void DocumentManager::applyExternalRead(const QString &path,
                                        const ReadResult &read) {
    const int row = indexForPath(path);
    if (row < 0) return;
    auto &document = m_documents[row];
    if (document.saveInFlight) return;
    if (!read.ok) {
        const bool missing = !QFileInfo::exists(document.path);
        if (missing) {
            unwatchPath(document.path);
        } else {
            rewatchPath(document.path);
        }
        document.missing = missing;
        notifyDocument(row, {MissingRole});
        if (row == m_activeIndex) emit activeDocumentChanged();
        return;
    }
    rewatchPath(document.path);
    if (read.text == document.diskText) {
        const bool wasMissing = document.missing;
        const bool mtimeChanged = document.diskMtime != read.mtime;
        document.diskMtime = read.mtime;
        document.diskSize = read.size;
        document.missing = false;
        document.loadState = LoadState::Ready;
        if (wasMissing) {
            notifyDocument(row, {MissingRole});
            if (row == m_activeIndex) emit activeDocumentChanged();
            document.persistDirty = true;
            schedulePersist(false);
        } else if (mtimeChanged) {
            document.persistDirty = true;
            schedulePersist(true);
        }
        return;
    }

    if (document.modified) {
        document.missing = false;
        const bool matchesLocal = (m_boundEditor && m_boundDocumentId == document.id)
            ? m_boundEditor->buffer().equalsText(read.text)
            : (read.text == document.text);
        if (matchesLocal) {
            document.text = read.text;
            document.editorTextDirty = false;
            document.diskText = read.text;
            document.diskMtime = read.mtime;
            document.diskSize = read.size;
            document.utf8Bom = read.bom;
            document.crlf = read.crlf;
            document.pendingExternalText.clear();
            document.pendingExternalMtime = 0;
            document.modified = false;
            document.externalConflict = false;
            document.loadState = LoadState::Ready;
            document.persistDirty = true;
            if (m_boundEditor && m_boundDocumentId == document.id) {
                m_boundEditor->markClean();
            }
            notifyDocument(row, {MissingRole, ModifiedRole, ConflictRole});
            if (row == m_activeIndex) {
                emit activeStateChanged();
                emit activeDocumentChanged();
            }
            schedulePersist(false);
            return;
        }
        document.pendingExternalText = read.text;
        document.pendingExternalMtime = read.mtime;
        document.pendingExternalBom = read.bom;
        document.pendingExternalCrlf = read.crlf;
        document.externalConflict = true;
        notifyDocument(row, {MissingRole, ConflictRole});
        if (row == m_activeIndex) {
            emit activeStateChanged();
            emit activeDocumentChanged();
        }
        return;
    }

    applyRead(document, read);
    document.missing = false;
    document.cursor = std::clamp(document.cursor, 0, int(document.text.size()));
    document.persistDirty = true;
    syncBoundEditorAfterDiskRead(row);
    notifyDocument(row, {MissingRole, ModifiedRole, ConflictRole});
    if (row == m_activeIndex) {
        emit activeStateChanged();
        emit activeTextChanged();
        emit activeDocumentChanged();
    }
    schedulePersist(false);
}

void DocumentManager::notifyDocument(int index, const QVector<int> &roles) {
    if (index >= 0 && index < m_documents.size()) emit dataChanged(this->index(index), this->index(index), roles);
}
