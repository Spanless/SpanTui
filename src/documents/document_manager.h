#pragma once

#include "core/operation_outcome.h"

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QFuture>
#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <optional>

class EditorController;

// Not final: qml_types.h derives from this for QML registration.
class DocumentManager : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged FINAL)
    Q_PROPERTY(int activeIndex READ activeIndex NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeName READ activeName NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activePath READ activePath NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeRelativePath READ activeRelativePath NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeText READ activeText NOTIFY activeTextChanged FINAL)
    Q_PROPERTY(bool activeMarkdown READ activeMarkdown NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QUrl activeBaseUrl READ activeBaseUrl NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(bool activeMissing READ activeMissing NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(bool activeModified READ activeModified NOTIFY activeStateChanged FINAL)
    Q_PROPERTY(bool activeConflict READ activeConflict NOTIFY activeStateChanged FINAL)
    Q_PROPERTY(QString activeLineEnding READ activeLineEnding NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeEncoding READ activeEncoding NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(int activeContentRevision READ activeContentRevision NOTIFY activeTextChanged FINAL)
    Q_PROPERTY(bool activeIsDiff READ activeIsDiff NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeDiffScope READ activeDiffScope NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeDiffCommit READ activeDiffCommit NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeDiffFilePath READ activeDiffFilePath NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeDiffOldPath READ activeDiffOldPath NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(QString activeDiffStatus READ activeDiffStatus NOTIFY activeDocumentChanged FINAL)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged FINAL)

public:
    enum Role {
        PathRole = Qt::UserRole + 1,
        NameRole,
        MissingRole,
        ModifiedRole,
        ConflictRole,
        GitStatusRole,
        IsDiffRole,
        DiffScopeRole,
        DiffCommitRole,
        DiffFilePathRole,
        DiffOldPathRole,
        DiffStatusRole
    };
    using GitStatusResolver = std::function<QString(const QString &path)>;
    using DiffGitStatusResolver = std::function<std::optional<QString>(const QString &relativePath)>;

    explicit DocumentManager(QObject *parent = nullptr);
    ~DocumentManager() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool initialize(const QString &databasePath);
    int activeIndex() const;
    QString activeName() const;
    QString activePath() const;
    QString activeRelativePath() const;
    QString activeText() const;
    bool activeMarkdown() const;
    QUrl activeBaseUrl() const;
    bool activeMissing() const;
    bool activeModified() const;
    bool activeConflict() const;
    QString activeLineEnding() const;
    QString activeEncoding() const;
    int activeContentRevision() const;
    bool activeIsDiff() const;
    QString activeDiffScope() const;
    QString activeDiffCommit() const;
    QString activeDiffFilePath() const;
    QString activeDiffOldPath() const;
    QString activeDiffStatus() const;
    bool loading() const;
    Q_INVOKABLE bool loadingAt(int index) const;
    Q_INVOKABLE QString textAt(int index) const;
    Q_INVOKABLE QString pathAt(int index) const;
    Q_INVOKABLE int cursorAt(int index) const;
    Q_INVOKABLE bool modifiedAt(int index) const;
    Q_INVOKABLE bool conflictAt(int index) const;
    Q_INVOKABLE int contentRevisionAt(int index) const;
    Q_INVOKABLE QString gitStatusAt(int index) const;
    Q_INVOKABLE int indexForCanonicalPath(const QString &path) const;
    Q_INVOKABLE int indexForDiff(const QString &scope, const QString &commitHash, const QString &filePath) const;

    Q_INVOKABLE bool openFile(const QString &path);
    Q_INVOKABLE bool openFileAt(const QString &path, int oneBasedLine, int oneBasedColumn = 1);
    Q_INVOKABLE bool openDiff(const QString &scope, const QString &commitHash, const QString &filePath,
                              const QString &oldPath = {}, const QString &status = {});
    Q_INVOKABLE void activate(int index);
    Q_INVOKABLE void setDocumentCursor(int index, int position);
    Q_INVOKABLE void setDocumentText(int index, const QString &text, int cursorPosition = -1);
    Q_INVOKABLE void bindEditor(int index, EditorController *editor);
    Q_INVOKABLE void unbindEditor(EditorController *editor);
    Q_INVOKABLE void syncBoundEditor(EditorController *editor);
    Q_INVOKABLE bool saveDocument(int index);
    Q_INVOKABLE bool saveActiveDocument();
    Q_INVOKABLE void keepLocalChanges(int index);
    Q_INVOKABLE bool reloadFromDisk(int index);
    Q_INVOKABLE bool closeDocument(int index);
    Q_INVOKABLE void closeOthers(int keepIndex);
    Q_INVOKABLE void closeAll();
    Q_INVOKABLE void updatePath(const QString &oldPath, const QString &newPath);
    Q_INVOKABLE void markPathDeleted(const QString &path);
    Q_INVOKABLE void refreshPath(const QString &path);
    Q_INVOKABLE void flush();
    void setOwnerScope(const QString &projectPath, const QString &tileId);
    void setGitStatusResolver(GitStatusResolver resolver);
    void setDiffGitStatusResolver(DiffGitStatusResolver resolver);
    void refreshGitStatuses();
    void beginLoading(const QString &title);
    void endLoading();
    void markDocumentLoading(qulonglong id, bool loading);

signals:
    void countChanged();
    void activeDocumentChanged();
    void activeTextChanged();
    void activeStateChanged();
    void errorOccurred(const QString &message);
    void loadingChanged();
    void progressStarted(const QString &title);
    void progressChanged(qreal fraction, const QString &detail);
    void progressFinished(span::core::OperationOutcome outcome,
                          const QString &detail);
    void documentActivated();
    void saveFinished(int index, bool ok);
    void reloadFinished(int index, bool ok);

private:
    enum class LoadState : quint8 {
        Ready,
        LoadingInitial,
    };

    struct Document {
        qulonglong id = 0;
        QString path;
        QString name;
        QString text;
        QString diskText;
        QString pendingExternalText;
        int cursor = 0;
        qint64 diskMtime = 0;
        qint64 diskSize = -1;
        qint64 pendingExternalMtime = 0;
        int contentRevision = 0;
        bool markdown = false;
        bool missing = false;
        bool modified = false;
        bool externalConflict = false;
        bool utf8Bom = false;
        bool crlf = false;
        bool pendingExternalBom = false;
        bool pendingExternalCrlf = false;
        bool isDiff = false;
        LoadState loadState = LoadState::Ready;
        bool editorTextDirty = false;
        bool persistDirty = false;
        bool saveInFlight = false;
        bool pendingSave = false;
        bool pendingReload = false;
        bool suppressedExternalChange = false;
        quint64 saveGeneration = 0;
        quint64 inFlightSaveGeneration = 0;
        quint64 reloadGeneration = 0;
        QElapsedTimer lastSelfSaveTimer;
        QString diffScope;
        QString diffCommit;
        QString diffFilePath;
        QString diffOldPath;
        QString diffStatus;
    };

    struct ReadResult {
        bool ok = false;
        QString text;
        QString error;
        qint64 mtime = 0;
        qint64 size = -1;
        bool bom = false;
        bool crlf = false;
    };

    struct WriteResult {
        bool ok = false;
        QString error;
        qint64 mtime = 0;
        qint64 size = -1;
    };

    static void normalizeLineEndings(QString &text);
    static bool isMarkdownPath(const QString &path);
    static void applyRead(Document &document, const ReadResult &read);

    static QString normalizedPath(const QString &path);
    static QString normalizedRelativeDiffPath(const QString &path);
    static bool isSafeCommitId(const QString &hash);
    QString resolvedGitStatus(const Document &document) const;
    static ReadResult readTextFile(const QString &path);
    static WriteResult writeTextFile(const QString &path, const QString &text, bool utf8Bom, bool crlf);
    int indexForPath(const QString &path) const;
    int rowForDocumentId(qulonglong id) const;
    Document *activeDocument();
    const Document *activeDocument() const;
    void materializeBoundEditorText(int index = -1);
    void flushPendingSavesSync();
    void syncBoundEditorAfterDiskRead(int row);
    void handleBoundEditorMutated(int cursorOffset);
    void handleBoundEditorCursorChanged();
    void notifyDocument(int index, const QVector<int> &roles = {});
    void schedulePersist(bool cursorOnly = false);
    void watchPath(const QString &path);
    void unwatchPath(const QString &path);
    void rewatchPath(const QString &path);
    void applyPendingOpenLocation(Document &document);
    void handleExternalChange(const QString &path, bool fromWatcher = false);
    void applyExternalRead(const QString &path, const ReadResult &read);
    void readDocumentAsync(qulonglong documentId, const QString &path, const QString &title,
                           std::function<void(int row, const ReadResult &read)> apply,
                           bool cancelOnExternalChange = true);
    void restore();

    QVector<Document> m_documents;
    qulonglong m_nextDocumentId = 1;
    int m_activeIndex = -1;
    QString m_connectionName;
    QFileSystemWatcher m_watcher;
    QSet<QString> m_watchedPaths;
    QTimer m_persistTimer;
    bool m_persistStructuralPending = false;
    bool m_tabsPruneNeeded = false;
    QHash<QString, quint64> m_externalChangeGenerations;
    QHash<QString, QPair<int, int>> m_pendingOpenLocations;
    QString m_ownerProjectPath = QStringLiteral("");
    QString m_ownerTileId = QStringLiteral("");
    QSet<qulonglong> m_loadingDocumentIds;
    QPointer<EditorController> m_boundEditor;
    qulonglong m_boundDocumentId = 0;
    quint64 m_bindingEpoch = 0;
    bool m_syncingBoundEditor = false;
    QMetaObject::Connection m_boundMutatedConn;
    QMetaObject::Connection m_boundCursorConn;
    QHash<quint64, QFuture<WriteResult>> m_pendingWrites;
    quint64 m_nextWriteToken = 1;
    GitStatusResolver m_gitStatusResolver;
    DiffGitStatusResolver m_diffGitStatusResolver;
    int m_progressDepth = 0;
    QString m_progressError;
};
