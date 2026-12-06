#pragma once

#include <QElapsedTimer>
#include <QString>
#include <QStringView>
#include <QVector>

#include <deque>

struct TextPosition {
    int line = 1;
    int column = 1;

    bool operator==(const TextPosition &other) const { return line == other.line && column == other.column; }
    bool operator!=(const TextPosition &other) const { return !(*this == other); }
};

class TextBuffer {
public:
    TextBuffer();

    void setText(const QString &text);
    void clear();
    QString toText() const;
    bool equalsText(QStringView text) const;
    QString slice(int startOffset, int endOffset) const;

    int totalLength() const { return m_totalLength; }
    int lineCount() const { return int(m_lines.size()); }
    const QVector<QString> &lines() const { return m_lines; }
    QString lineText(int oneBasedLine) const;
    int lineLength(int oneBasedLine) const;
    int maxColumns(int tabWidth) const;

    int offsetForLine(int oneBasedLine) const;
    int offsetForPosition(int oneBasedLine, int oneBasedColumn) const;
    TextPosition positionForOffset(int offset) const;
    int lineForOffset(int offset) const;

    bool replaceRange(int startOffset, int endOffset, const QString &inserted, int cursorBefore, int anchorBefore,
                      bool allowCoalesce = false);

    bool insertNewlineAutoIndent(int cursorOffset, int anchorOffset, int *newCursorOut);
    bool indentSelection(int cursorOffset, int anchorOffset, bool outdent, int tabWidth, int *newCursorOut,
                         int *newAnchorOut);

    bool canUndo() const { return !m_undoStack.empty(); }
    bool canRedo() const { return !m_redoStack.empty(); }
    int undoDepth() const { return int(m_undoStack.size()); }
    qint64 undoBytes() const { return m_undoBytes; }
    bool undo(int *cursorOut, int *anchorOut);
    bool redo(int *cursorOut, int *anchorOut);
    void clearHistory();

    quint64 stateId() const { return m_currentStateId; }
    quint64 cleanStateId() const { return m_cleanStateId; }
    bool isAtCleanState() const { return m_cleanStateId != 0 && m_currentStateId == m_cleanStateId; }
    void breakUndoCoalescing();
    void markClean()
    {
        m_cleanStateId = m_currentStateId;
        breakUndoCoalescing();
    }
    void setCleanStateId(quint64 id)
    {
        m_cleanStateId = id;
        breakUndoCoalescing();
    }
    void invalidateCleanState() { m_cleanStateId = 0; }

    static QString normalizeLineEndings(const QString &text);
    static int expandedColumns(const QString &text, int tabWidth);
    static int leadingIndentColumns(const QString &text, int tabWidth);

private:
    struct EditOp {
        int startOffset = 0;
        QString removedText;
        QString insertedText;
        int cursorBefore = 0;
        int anchorBefore = 0;
        int cursorAfter = 0;
        int anchorAfter = 0;
        qint64 timestampMs = 0;
        quint64 stateBefore = 0;
        quint64 stateAfter = 0;
        bool coalesceable = false;
    };

    void ensureOffsetsThrough(int rowIndex) const;
    void ensureOffsetsForOffset(int offset) const;
    void applyMutation(int startOffset, int removedLen, const QString &inserted);
    void rebuildColumnCache(int tabWidth) const;
    void trimUndoHistory();
    static qint64 editOpBytes(const EditOp &op);

    QVector<QString> m_lines;
    int m_totalLength = 0;

    mutable QVector<int> m_lineOffsets;
    mutable int m_validOffsetsPrefix = 1;

    mutable int m_cachedTabWidth = 4;
    mutable QVector<int> m_lineColumns;
    mutable int m_maxColumns = 0;
    mutable bool m_columnsDirty = true;
    mutable bool m_maxColumnsDirty = false;

    std::deque<EditOp> m_undoStack;
    std::deque<EditOp> m_redoStack;
    qint64 m_undoBytes = 0;
    quint64 m_nextStateId = 1;
    quint64 m_currentStateId = 1;
    quint64 m_cleanStateId = 1;
    QElapsedTimer m_clock;
};
