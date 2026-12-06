#pragma once

#include "documents/text_buffer.h"

#include <QHash>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QVector>

class EditorController : public QObject {
    Q_OBJECT
    Q_PROPERTY(int cursorLine READ cursorLine NOTIFY cursorInfoChanged FINAL)
    Q_PROPERTY(int cursorColumn READ cursorColumn NOTIFY cursorInfoChanged FINAL)
    Q_PROPERTY(int selectionLength READ selectionLength NOTIFY cursorInfoChanged FINAL)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY cursorInfoChanged FINAL)
    Q_PROPERTY(int cursorOffset READ cursorOffset NOTIFY cursorInfoChanged FINAL)
    Q_PROPERTY(int matchCount READ matchCount NOTIFY searchChanged FINAL)
    Q_PROPERTY(int currentMatchIndex READ currentMatchIndex NOTIFY searchChanged FINAL)
    Q_PROPERTY(bool searchValid READ searchValid NOTIFY searchChanged FINAL)
    Q_PROPERTY(int lineCount READ lineCount NOTIFY documentMetricsChanged FINAL)
    Q_PROPERTY(int maxColumns READ maxColumns NOTIFY documentMetricsChanged FINAL)
    Q_PROPERTY(bool hasDocument READ hasDocument NOTIFY documentMetricsChanged FINAL)
    Q_PROPERTY(int tabWidth READ tabWidth WRITE setTabWidth NOTIFY tabWidthChanged FINAL)
    Q_PROPERTY(bool readOnly READ readOnly WRITE setReadOnly NOTIFY readOnlyChanged FINAL)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY undoStateChanged FINAL)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY undoStateChanged FINAL)
    Q_PROPERTY(int gitAddedCount READ gitAddedCount NOTIFY gitDiffChanged FINAL)
    Q_PROPERTY(int gitDeletedCount READ gitDeletedCount NOTIFY gitDiffChanged FINAL)

public:
    explicit EditorController(QObject *parent = nullptr);

    int cursorLine() const;
    int cursorColumn() const;
    int selectionLength() const;
    bool hasSelection() const;
    int cursorOffset() const { return m_cursorOffset; }
    int selectionAnchor() const { return m_selectionAnchor; }
    int matchCount() const;
    int currentMatchIndex() const { return m_currentMatchIndex; }
    bool searchValid() const;
    int lineCount() const;
    int maxColumns() const;
    bool hasDocument() const { return m_hasDocument; }
    int tabWidth() const { return m_tabWidth; }
    void setTabWidth(int width);
    bool readOnly() const { return m_readOnly; }
    void setReadOnly(bool readOnly);
    bool canUndo() const { return m_buffer.canUndo(); }
    bool canRedo() const { return m_buffer.canRedo(); }
    int gitAddedCount() const { return m_gitAddedCount; }
    int gitDeletedCount() const { return m_gitDeletedCount; }

    Q_INVOKABLE void setText(const QString &text);
    Q_INVOKABLE QString text() const;
    Q_INVOKABLE void clearDocument();
    Q_INVOKABLE QString lineText(int oneBasedLine) const;
    Q_INVOKABLE QString gitStatusAt(int oneBasedLine) const;
    Q_INVOKABLE bool deletionBeforeAt(int oneBasedLine) const;

    void loadDocument(const QString &text, int cursorOffset, qulonglong documentId, int documentRevision, bool isClean);
    qulonglong documentId() const { return m_documentId; }
    int documentRevision() const { return m_documentRevision; }
    void clearDocumentIdentity()
    {
        m_documentId = 0;
        m_documentRevision = -1;
    }
    quint64 bufferStateId() const { return m_buffer.stateId(); }
    bool isClean() const { return m_buffer.isAtCleanState(); }
    void breakUndoCoalescing() { m_buffer.breakUndoCoalescing(); }
    void markClean() { m_buffer.markClean(); }
    void setCleanStateId(quint64 id) { m_buffer.setCleanStateId(id); }
    void invalidateCleanState() { m_buffer.invalidateCleanState(); }

    Q_INVOKABLE void setCursorInfo(int line, int column, int selectionLength);
    Q_INVOKABLE void setCursorOffset(int offset, bool keepAnchor = false);
    Q_INVOKABLE void setSelection(int anchorOffset, int cursorOffset);
    Q_INVOKABLE void setCursorPosition(int oneBasedLine, int oneBasedColumn, bool keepAnchor = false);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void selectWordAt(int offset);
    Q_INVOKABLE void selectLineAt(int oneBasedLine);
    Q_INVOKABLE QString selectedText() const;
    Q_INVOKABLE QString copySelectionOrLine() const;

    Q_INVOKABLE bool insertText(const QString &text, bool allowCoalesce = false);
    Q_INVOKABLE bool insertNewline();
    Q_INVOKABLE bool indent(bool outdent);
    Q_INVOKABLE bool deleteBackward(bool byWord = false);
    Q_INVOKABLE bool deleteForward(bool byWord = false);
    Q_INVOKABLE QString cutSelection();
    Q_INVOKABLE bool undo();
    Q_INVOKABLE bool redo();

    void moveCursorLeft(bool select, bool byWord);
    void moveCursorRight(bool select, bool byWord);
    void moveCursorVertical(int deltaLines, bool select);
    void moveCursorLineStart(bool select, bool smart = true);
    void moveCursorLineEnd(bool select);
    void moveCursorDocumentStart(bool select);
    void moveCursorDocumentEnd(bool select);

    Q_INVOKABLE void setSearch(const QString &query, bool caseSensitive, bool wholeWord, bool regex);
    Q_INVOKABLE void clearSearch();
    Q_INVOKABLE QVariantMap nextMatch(int cursorPosition, bool backwards) const;
    Q_INVOKABLE bool stepSearch(bool backwards);
    Q_INVOKABLE int goToLine(int oneBasedLine) const;
    Q_INVOKABLE int lineForOffset(int offset) const;
    Q_INVOKABLE QVariantMap highlightLines() const;
    Q_INVOKABLE void setBaseContent(const QString &text, bool existsInHead);
    Q_INVOKABLE void clearBaseContent();

    int offsetForLine(int oneBasedLine) const;
    int offsetForPosition(int oneBasedLine, int oneBasedColumn) const;
    TextPosition positionForOffset(int offset) const;
    int totalLength() const { return m_buffer.totalLength(); }
    const QVector<QPair<int, int>> &searchMatches() const { return m_matches; }
    const TextBuffer &buffer() const { return m_buffer; }

    void setGitDiffDelayForTesting(int ms) { m_gitDiffTimer.setInterval(ms); }

signals:
    void cursorInfoChanged();
    void searchChanged();
    void documentMetricsChanged();
    void tabWidthChanged();
    void readOnlyChanged();
    void undoStateChanged();
    void gitDiffChanged();
    void contentEdited(const QString &text, int cursorOffset);
    void documentMutated(int cursorOffset);
    void cursorVisualChanged();
    void repaintRequested();
    void scrollToCursorRequested();
    void readOnlyRejected();

private:
    void rebuildGitLines();
    void syncCursorMetrics(bool resetPreferredColumn = true);
    void finishMutation(int nextCursor, int nextAnchor);
    void rerunSearch();
    int previousGraphemeOffset(int offset) const;
    int nextGraphemeOffset(int offset) const;
    int previousWordOffset(int offset) const;
    int nextWordOffset(int offset) const;

    TextBuffer m_buffer;
    bool m_hasDocument = false;
    qulonglong m_documentId = 0;
    int m_documentRevision = -1;
    int m_cursorOffset = 0;
    int m_selectionAnchor = 0;
    int m_cursorLine = 1;
    int m_cursorColumn = 1;
    int m_selectionLength = 0;
    int m_preferredColumn = -1;
    int m_tabWidth = 4;
    bool m_readOnly = false;

    QVector<QPair<int, int>> m_matches;
    int m_currentMatchIndex = 0;
    QString m_searchQuery;
    bool m_searchCaseSensitive = false;
    bool m_searchWholeWord = false;
    bool m_searchRegex = false;
    bool m_searchValid = true;

    bool m_hasBase = false;
    QStringList m_baseLines;
    bool m_existsInHead = false;
    bool m_gitAllAdded = false;
    quint64 m_gitDiffGeneration = 0;
    QHash<int, QString> m_gitStatuses;
    QSet<int> m_deletedBefore;
    int m_gitAddedCount = 0;
    int m_gitDeletedCount = 0;
    QTimer m_gitDiffTimer;
};
