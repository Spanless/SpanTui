#include "documents/document_manager.h"

#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QtConcurrent>

namespace {
constexpr qint64 kAsyncRefreshBytes = 1024 * 1024;
}

void DocumentManager::watchPath(const QString &path) {
    if (QFileInfo::exists(path) && !m_watcher.files().contains(path)) m_watcher.addPath(path);
}

void DocumentManager::rewatchPath(const QString &path)
{
    if (m_watcher.files().contains(path)) {
        m_watcher.removePath(path);
    }
    watchPath(path);
}

void DocumentManager::handleExternalChange(const QString &path) {
    const int row = indexForPath(path);
    if (row < 0) return;
    const QString documentPath = m_documents.at(row).path;
    const qulonglong documentId = m_documents.at(row).id;
    if (QFileInfo(documentPath).size() >= kAsyncRefreshBytes) {
        beginLoading(tr("Refreshing %1").arg(m_documents.at(row).name));
        markDocumentLoading(documentId, true);
        const quint64 generation =
            m_externalChangeGenerations.value(normalizedPath(documentPath));
        auto *watcher = new QFutureWatcher<ReadResult>(this);
        connect(watcher, &QFutureWatcher<ReadResult>::finished, this,
                [this, watcher, documentPath, documentId, generation]() {
            const ReadResult read = watcher->result();
            watcher->deleteLater();
            markDocumentLoading(documentId, false);
            endLoading();
            // Superseded by a newer external change or reload.
            if (m_externalChangeGenerations.value(normalizedPath(documentPath))
                != generation) {
                return;
            }
            const int current = indexForPath(documentPath);
            if (current < 0 || m_documents.at(current).id != documentId) {
                return;
            }
            if (read.ok && read.mtime < m_documents.at(current).diskMtime) {
                return;
            }
            applyExternalRead(documentPath, read);
        });
        watcher->setFuture(QtConcurrent::run([documentPath]() {
            return readTextFile(documentPath);
        }));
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
    if (!read.ok) {
        document.missing = !QFileInfo::exists(document.path);
        notifyDocument(row, {MissingRole});
        if (row == m_activeIndex) emit activeDocumentChanged();
        return;
    }
    watchPath(document.path);
    if (read.text == document.diskText) {
        const bool wasMissing = document.missing;
        document.diskMtime = read.mtime;
        document.missing = false;
        if (wasMissing) {
            notifyDocument(row, {MissingRole});
            if (row == m_activeIndex) emit activeDocumentChanged();
            schedulePersist();
        }
        return;
    }

    if (document.modified) {
        document.missing = false;
        if (read.text == document.text) {
            document.diskText = read.text;
            document.diskMtime = read.mtime;
            document.utf8Bom = read.bom;
            document.crlf = read.crlf;
            document.pendingExternalText.clear();
            document.pendingExternalMtime = 0;
            document.modified = false;
            document.externalConflict = false;
            notifyDocument(row, {MissingRole, ModifiedRole, ConflictRole});
            if (row == m_activeIndex) {
                emit activeStateChanged();
                emit activeDocumentChanged();
            }
            schedulePersist();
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
    notifyDocument(row, {MissingRole, ModifiedRole, ConflictRole});
    if (row == m_activeIndex) {
        emit activeStateChanged();
        emit activeTextChanged();
        emit activeDocumentChanged();
    }
    schedulePersist();
}

void DocumentManager::notifyDocument(int index, const QVector<int> &roles) {
    if (index >= 0 && index < m_documents.size()) emit dataChanged(this->index(index), this->index(index), roles);
}
