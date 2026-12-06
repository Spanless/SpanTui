#include "documents/text_buffer.h"

#include "graphics/unicode_text.h"

#include <algorithm>

namespace {

constexpr int kMaxUndoDepth = 2000;
constexpr qint64 kMaxUndoBytes = 48 * 1024 * 1024;
constexpr qint64 kUndoCoalesceMs = 400;
constexpr int kDefaultTabWidth = 4;

bool isMatchingClosingBracket(QChar open, QChar close)
{
    return (open == QLatin1Char('{') && close == QLatin1Char('}'))
        || (open == QLatin1Char('(') && close == QLatin1Char(')'))
        || (open == QLatin1Char('[') && close == QLatin1Char(']'));
}

bool isOpeningBracket(QChar ch)
{
    return ch == QLatin1Char('{') || ch == QLatin1Char('(') || ch == QLatin1Char('[');
}

bool isCoalesceableChar(const QString &text)
{
    if (text.size() != 1) {
        return false;
    }
    const QChar ch = text.at(0);
    return ch != QLatin1Char('\n') && ch != QLatin1Char('\t') && !ch.isSpace();
}

}

TextBuffer::TextBuffer()
{
    m_lines.push_back(QString());
    m_lineOffsets.push_back(0);
    m_validOffsetsPrefix = 1;
    m_clock.start();
}

QString TextBuffer::normalizeLineEndings(const QString &text)
{
    const qsizetype firstCr = text.indexOf(QLatin1Char('\r'));
    if (firstCr < 0) {
        return text;
    }
    QString clean;
    clean.reserve(text.size());
    clean.append(QStringView(text).left(firstCr));
    const QChar *data = text.constData();
    const qsizetype len = text.size();
    for (qsizetype i = firstCr; i < len; ++i) {
        if (data[i] == QLatin1Char('\r')) {
            clean.append(QLatin1Char('\n'));
            if (i + 1 < len && data[i + 1] == QLatin1Char('\n')) {
                ++i;
            }
        } else {
            clean.append(data[i]);
        }
    }
    return clean;
}

int TextBuffer::expandedColumns(const QString &text, int tabWidth)
{
    return span::graphics::unicode::displayColumns(text, tabWidth);
}

int TextBuffer::leadingIndentColumns(const QString &text, int tabWidth)
{
    const int width = std::max(1, tabWidth);
    int columns = 0;
    for (const QChar ch : text) {
        if (ch == QLatin1Char('\t')) {
            columns += width - (columns % width);
        } else if (ch == QLatin1Char(' ')) {
            ++columns;
        } else {
            break;
        }
    }
    return columns;
}

void TextBuffer::setText(const QString &text)
{
    const QString clean = normalizeLineEndings(text);
    const qsizetype newlineCount = clean.count(QLatin1Char('\n'));
    m_lines.clear();
    m_lines.reserve(newlineCount + 1);
    m_totalLength = int(clean.size());

    qsizetype start = 0;
    while (true) {
        const qsizetype end = clean.indexOf(QLatin1Char('\n'), start);
        m_lines.push_back(clean.mid(start, end < 0 ? -1 : end - start));
        if (end < 0) {
            break;
        }
        start = end + 1;
    }
    if (m_lines.isEmpty()) {
        m_lines.push_back(QString());
    }

    m_lineOffsets.resize(m_lines.size());
    m_lineOffsets[0] = 0;
    m_validOffsetsPrefix = 1;
    m_columnsDirty = true;
    m_maxColumnsDirty = false;
    clearHistory();
    m_currentStateId = ++m_nextStateId;
    m_cleanStateId = m_currentStateId;
}

void TextBuffer::clear()
{
    setText(QString());
}

QString TextBuffer::toText() const
{
    if (m_lines.size() == 1) {
        return m_lines.at(0);
    }
    QString out;
    out.reserve(m_totalLength);
    for (int i = 0; i < m_lines.size(); ++i) {
        if (i > 0) {
            out.append(QLatin1Char('\n'));
        }
        out.append(m_lines.at(i));
    }
    return out;
}

bool TextBuffer::equalsText(QStringView text) const
{
    if (text.size() != m_totalLength) {
        return false;
    }
    qsizetype pos = 0;
    for (int i = 0; i < m_lines.size(); ++i) {
        if (i > 0) {
            if (pos >= text.size() || text.at(pos) != QLatin1Char('\n')) {
                return false;
            }
            ++pos;
        }
        const QString &line = m_lines.at(i);
        if (text.sliced(pos, line.size()) != QStringView(line)) {
            return false;
        }
        pos += line.size();
    }
    return pos == text.size();
}

QString TextBuffer::slice(int startOffset, int endOffset) const
{
    const int from = std::clamp(startOffset, 0, m_totalLength);
    const int to = std::clamp(endOffset, from, m_totalLength);
    if (from == to) {
        return {};
    }
    const TextPosition startPos = positionForOffset(from);
    const TextPosition endPos = positionForOffset(to);
    const int startRow = startPos.line - 1;
    const int endRow = endPos.line - 1;
    const int startCol = startPos.column - 1;
    const int endCol = endPos.column - 1;

    if (startRow == endRow) {
        return m_lines.at(startRow).mid(startCol, endCol - startCol);
    }

    QString out;
    out.reserve(to - from);
    out.append(QStringView(m_lines.at(startRow)).mid(startCol));
    for (int row = startRow + 1; row < endRow; ++row) {
        out.append(QLatin1Char('\n'));
        out.append(m_lines.at(row));
    }
    out.append(QLatin1Char('\n'));
    out.append(QStringView(m_lines.at(endRow)).left(endCol));
    return out;
}

QString TextBuffer::lineText(int oneBasedLine) const
{
    const int row = oneBasedLine - 1;
    if (row < 0 || row >= m_lines.size()) {
        return {};
    }
    return m_lines.at(row);
}

int TextBuffer::lineLength(int oneBasedLine) const
{
    const int row = oneBasedLine - 1;
    if (row < 0 || row >= m_lines.size()) {
        return 0;
    }
    return int(m_lines.at(row).size());
}

void TextBuffer::rebuildColumnCache(int tabWidth) const
{
    m_cachedTabWidth = std::max(1, tabWidth);
    m_lineColumns.resize(m_lines.size());
    int widest = 0;
    for (int i = 0; i < m_lines.size(); ++i) {
        const int cols = expandedColumns(m_lines.at(i), m_cachedTabWidth);
        m_lineColumns[i] = cols;
        widest = std::max(widest, cols);
    }
    m_maxColumns = widest;
    m_columnsDirty = false;
    m_maxColumnsDirty = false;
}

int TextBuffer::maxColumns(int tabWidth) const
{
    const int width = std::max(1, tabWidth);
    if (m_columnsDirty || m_cachedTabWidth != width) {
        rebuildColumnCache(width);
    } else if (m_maxColumnsDirty) {
        int widest = 0;
        for (const int cols : m_lineColumns) {
            widest = std::max(widest, cols);
        }
        m_maxColumns = widest;
        m_maxColumnsDirty = false;
    }
    return m_maxColumns;
}

void TextBuffer::ensureOffsetsThrough(int rowIndex) const
{
    if (m_lines.isEmpty()) {
        return;
    }
    const int target = std::clamp(rowIndex, 0, int(m_lines.size()) - 1);
    if (m_lineOffsets.size() != m_lines.size()) {
        m_lineOffsets.resize(m_lines.size());
        m_lineOffsets[0] = 0;
        m_validOffsetsPrefix = 1;
    }
    if (m_validOffsetsPrefix <= target) {
        int row = std::max(1, m_validOffsetsPrefix);
        for (; row <= target; ++row) {
            m_lineOffsets[row] = m_lineOffsets[row - 1] + int(m_lines.at(row - 1).size()) + 1;
        }
        m_validOffsetsPrefix = target + 1;
    }
}

void TextBuffer::ensureOffsetsForOffset(int offset) const
{
    if (m_lines.isEmpty()) {
        return;
    }
    if (m_lineOffsets.size() != m_lines.size()) {
        m_lineOffsets.resize(m_lines.size());
        m_lineOffsets[0] = 0;
        m_validOffsetsPrefix = 1;
    }
    while (m_validOffsetsPrefix < m_lines.size() && m_lineOffsets.at(m_validOffsetsPrefix - 1) <= offset) {
        const int row = m_validOffsetsPrefix;
        m_lineOffsets[row] = m_lineOffsets.at(row - 1) + int(m_lines.at(row - 1).size()) + 1;
        ++m_validOffsetsPrefix;
    }
}

int TextBuffer::offsetForLine(int oneBasedLine) const
{
    if (oneBasedLine <= 1 || m_lines.isEmpty()) {
        return 0;
    }
    if (oneBasedLine > m_lines.size()) {
        return m_totalLength;
    }
    const int row = oneBasedLine - 1;
    ensureOffsetsThrough(row);
    return m_lineOffsets.at(row);
}

int TextBuffer::offsetForPosition(int oneBasedLine, int oneBasedColumn) const
{
    if (m_lines.isEmpty()) {
        return 0;
    }
    const int clampedLine = std::clamp(oneBasedLine, 1, int(m_lines.size()));
    const int start = offsetForLine(clampedLine);
    const int len = int(m_lines.at(clampedLine - 1).size());
    const int col = std::clamp(oneBasedColumn - 1, 0, len);
    return start + col;
}

TextPosition TextBuffer::positionForOffset(int offset) const
{
    if (m_lines.isEmpty()) {
        return {1, 1};
    }
    const int clamped = std::clamp(offset, 0, m_totalLength);
    ensureOffsetsForOffset(clamped);
    const auto begin = m_lineOffsets.cbegin();
    const auto end = begin + m_validOffsetsPrefix;
    const auto it = std::upper_bound(begin, end, clamped);
    const int row = std::max(0, int(std::distance(begin, it)) - 1);
    const int col = clamped - m_lineOffsets.at(row);
    return {row + 1, col + 1};
}

int TextBuffer::lineForOffset(int offset) const
{
    return positionForOffset(offset).line;
}

void TextBuffer::applyMutation(int startOffset, int removedLen, const QString &inserted)
{
    const int from = std::clamp(startOffset, 0, m_totalLength);
    const int to = std::clamp(from + std::max(0, removedLen), from, m_totalLength);

    const TextPosition startPos = positionForOffset(from);
    const TextPosition endPos = positionForOffset(to);
    const int startRow = startPos.line - 1;
    const int endRow = endPos.line - 1;
    const int startCol = startPos.column - 1;
    const int endCol = endPos.column - 1;

    const bool singleRowMutation = (startRow == endRow) && !inserted.contains(QLatin1Char('\n'));
    if (singleRowMutation) {
        QString &line = m_lines[startRow];
        line.replace(startCol, endCol - startCol, inserted);
        m_totalLength += int(inserted.size()) - (to - from);
        m_validOffsetsPrefix = std::max(1, std::min(m_validOffsetsPrefix, startRow + 1));
        if (!m_columnsDirty && startRow < m_lineColumns.size()) {
            const int prevCols = m_lineColumns.at(startRow);
            const int nextCols = expandedColumns(line, m_cachedTabWidth);
            m_lineColumns[startRow] = nextCols;
            if (!m_maxColumnsDirty) {
                if (nextCols >= m_maxColumns) {
                    m_maxColumns = nextCols;
                } else if (prevCols == m_maxColumns) {
                    m_maxColumnsDirty = true;
                }
            }
        }
        return;
    }

    const QString prefix = m_lines.at(startRow).left(startCol);
    const QString suffix = m_lines.at(endRow).mid(endCol);

    QVector<QString> replacement;
    qsizetype pos = 0;
    while (true) {
        const qsizetype nl = inserted.indexOf(QLatin1Char('\n'), pos);
        if (nl < 0) {
            replacement.push_back(inserted.mid(pos));
            break;
        }
        replacement.push_back(inserted.mid(pos, nl - pos));
        pos = nl + 1;
    }
    if (replacement.isEmpty()) {
        replacement.push_back(QString());
    }
    replacement.first().prepend(prefix);
    replacement.last().append(suffix);

    const int oldSpan = endRow - startRow + 1;
    const int newSpan = int(replacement.size());
    const bool trackColumns = !m_columnsDirty && int(m_lineColumns.size()) == int(m_lines.size());
    bool lostMax = false;
    if (trackColumns && !m_maxColumnsDirty) {
        for (int r = startRow; r <= endRow; ++r) {
            if (m_lineColumns.at(r) == m_maxColumns) {
                lostMax = true;
                break;
            }
        }
    }

    if (newSpan == oldSpan) {
        for (int i = 0; i < newSpan; ++i) {
            m_lines[startRow + i] = std::move(replacement[i]);
        }
    } else if (newSpan < oldSpan) {
        for (int i = 0; i < newSpan; ++i) {
            m_lines[startRow + i] = std::move(replacement[i]);
        }
        m_lines.remove(startRow + newSpan, oldSpan - newSpan);
    } else {
        for (int i = 0; i < oldSpan; ++i) {
            m_lines[startRow + i] = std::move(replacement[i]);
        }
        const int extra = newSpan - oldSpan;
        m_lines.insert(startRow + oldSpan, extra, QString());
        for (int i = 0; i < extra; ++i) {
            m_lines[startRow + oldSpan + i] = std::move(replacement[oldSpan + i]);
        }
    }

    m_totalLength += int(inserted.size()) - (to - from);
    m_lineOffsets.resize(m_lines.size());
    if (!m_lineOffsets.isEmpty()) {
        m_lineOffsets[0] = 0;
    }
    m_validOffsetsPrefix = std::max(1, std::min({m_validOffsetsPrefix, startRow + 1, int(m_lineOffsets.size())}));
    if (trackColumns) {
        if (newSpan < oldSpan) {
            m_lineColumns.remove(startRow + newSpan, oldSpan - newSpan);
        } else if (newSpan > oldSpan) {
            m_lineColumns.insert(startRow + oldSpan, newSpan - oldSpan, 0);
        }
        int widestInSpan = 0;
        for (int i = 0; i < newSpan; ++i) {
            const int cols = expandedColumns(m_lines.at(startRow + i), m_cachedTabWidth);
            m_lineColumns[startRow + i] = cols;
            widestInSpan = std::max(widestInSpan, cols);
        }
        if (!m_maxColumnsDirty) {
            if (widestInSpan >= m_maxColumns) {
                m_maxColumns = widestInSpan;
            } else if (lostMax) {
                m_maxColumnsDirty = true;
            }
        }
    } else {
        m_columnsDirty = true;
        m_maxColumnsDirty = false;
    }
}

qint64 TextBuffer::editOpBytes(const EditOp &op)
{
    return qint64(op.removedText.size() + op.insertedText.size()) * qint64(sizeof(QChar)) + qint64(sizeof(EditOp));
}

void TextBuffer::trimUndoHistory()
{
    while (int(m_undoStack.size()) > kMaxUndoDepth || (m_undoStack.size() > 1 && m_undoBytes > kMaxUndoBytes)) {
        m_undoBytes = std::max<qint64>(0, m_undoBytes - editOpBytes(m_undoStack.front()));
        m_undoStack.pop_front();
    }
}

bool TextBuffer::replaceRange(int startOffset, int endOffset, const QString &inserted, int cursorBefore,
                              int anchorBefore, bool allowCoalesce)
{
    const int from = std::clamp(std::min(startOffset, endOffset), 0, m_totalLength);
    const int to = std::clamp(std::max(startOffset, endOffset), 0, m_totalLength);
    const QString cleanInserted = normalizeLineEndings(inserted);
    if (from == to && cleanInserted.isEmpty()) {
        return false;
    }

    const QString removed = slice(from, to);
    if (removed == cleanInserted) {
        return false;
    }

    const qint64 nowMs = m_clock.elapsed();
    const int cursorAfter = from + int(cleanInserted.size());
    const bool coalesceable = allowCoalesce && removed.isEmpty() && isCoalesceableChar(cleanInserted);

    applyMutation(from, int(removed.size()), cleanInserted);
    m_redoStack.clear();

    if (coalesceable && !m_undoStack.empty()) {
        EditOp &prev = m_undoStack.back();
        if (prev.coalesceable && prev.removedText.isEmpty() && prev.stateAfter != m_cleanStateId
            && prev.startOffset + int(prev.insertedText.size()) == from
            && (nowMs - prev.timestampMs) <= kUndoCoalesceMs) {
            prev.insertedText.append(cleanInserted);
            prev.cursorAfter = cursorAfter;
            prev.anchorAfter = cursorAfter;
            prev.timestampMs = nowMs;
            prev.stateAfter = ++m_nextStateId;
            m_currentStateId = prev.stateAfter;
            m_undoBytes += qint64(cleanInserted.size()) * qint64(sizeof(QChar));
            trimUndoHistory();
            return true;
        }
    }

    EditOp op;
    op.startOffset = from;
    op.removedText = removed;
    op.insertedText = cleanInserted;
    op.cursorBefore = std::clamp(cursorBefore, 0, m_totalLength - int(cleanInserted.size()) + int(removed.size()));
    op.anchorBefore = std::clamp(anchorBefore, 0, m_totalLength - int(cleanInserted.size()) + int(removed.size()));
    op.cursorAfter = cursorAfter;
    op.anchorAfter = cursorAfter;
    op.timestampMs = nowMs;
    op.stateBefore = m_currentStateId;
    op.stateAfter = ++m_nextStateId;
    op.coalesceable = coalesceable;
    m_currentStateId = op.stateAfter;
    m_undoBytes += editOpBytes(op);
    m_undoStack.push_back(std::move(op));
    trimUndoHistory();
    return true;
}

bool TextBuffer::insertNewlineAutoIndent(int cursorOffset, int anchorOffset, int *newCursorOut)
{
    const int from = std::clamp(std::min(cursorOffset, anchorOffset), 0, m_totalLength);
    const int to = std::clamp(std::max(cursorOffset, anchorOffset), 0, m_totalLength);

    const TextPosition pos = positionForOffset(from);
    const QString line = lineText(pos.line);
    const QString beforeCaret = line.left(pos.column - 1);

    int indentEnd = 0;
    while (indentEnd < beforeCaret.size()
           && (beforeCaret.at(indentEnd) == QLatin1Char('\t') || beforeCaret.at(indentEnd) == QLatin1Char(' '))) {
        ++indentEnd;
    }
    const QString baseIndent = beforeCaret.left(indentEnd);
    const QString trimmedBefore = beforeCaret.trimmed();
    const QChar lastNonSpace = trimmedBefore.isEmpty() ? QChar() : trimmedBefore.at(trimmedBefore.size() - 1);

    const TextPosition endPos = positionForOffset(to);
    const QString afterCaret = lineText(endPos.line).mid(endPos.column - 1);
    const QChar firstAfter = afterCaret.isEmpty() ? QChar() : afterCaret.at(0);

    QString insertion = QStringLiteral("\n") + baseIndent;
    int cursorDelta = int(insertion.size());

    if (isOpeningBracket(lastNonSpace)) {
        if (isMatchingClosingBracket(lastNonSpace, firstAfter)) {
            insertion = QStringLiteral("\n") + baseIndent + QLatin1Char('\t') + QStringLiteral("\n") + baseIndent;
            cursorDelta = 1 + int(baseIndent.size()) + 1;
        } else {
            insertion.append(QLatin1Char('\t'));
            cursorDelta = int(insertion.size());
        }
    }

    if (!replaceRange(from, to, insertion, cursorOffset, anchorOffset, false)) {
        return false;
    }
    const int nextCursor = from + cursorDelta;
    if (!m_undoStack.empty()) {
        m_undoStack.back().cursorAfter = nextCursor;
        m_undoStack.back().anchorAfter = nextCursor;
    }
    if (newCursorOut) {
        *newCursorOut = nextCursor;
    }
    return true;
}

bool TextBuffer::indentSelection(int cursorOffset, int anchorOffset, bool outdent, int tabWidth, int *newCursorOut,
                                 int *newAnchorOut)
{
    const int width = std::max(1, tabWidth > 0 ? tabWidth : kDefaultTabWidth);
    const int clampedCursor = std::clamp(cursorOffset, 0, m_totalLength);
    const int clampedAnchor = std::clamp(anchorOffset, 0, m_totalLength);

    if (!outdent && clampedCursor == clampedAnchor) {
        if (!replaceRange(clampedCursor, clampedCursor, QStringLiteral("\t"), clampedCursor, clampedAnchor, false)) {
            return false;
        }
        const int next = clampedCursor + 1;
        if (newCursorOut) {
            *newCursorOut = next;
        }
        if (newAnchorOut) {
            *newAnchorOut = next;
        }
        return true;
    }

    const int selStart = std::min(clampedCursor, clampedAnchor);
    const int selEnd = std::max(clampedCursor, clampedAnchor);
    const TextPosition startPos = positionForOffset(selStart);
    TextPosition endPos = positionForOffset(selEnd);
    if (endPos.line > startPos.line && endPos.column == 1) {
        --endPos.line;
    }

    const int blockStartOffset = offsetForLine(startPos.line);
    const int blockEndOffset = offsetForLine(endPos.line) + lineLength(endPos.line);

    QString rebuilt;
    rebuilt.reserve((blockEndOffset - blockStartOffset) + (endPos.line - startPos.line + 1));
    int firstLineDelta = 0;
    int totalDelta = 0;
    bool changed = false;

    for (int ln = startPos.line; ln <= endPos.line; ++ln) {
        if (ln > startPos.line) {
            rebuilt.append(QLatin1Char('\n'));
        }
        const QString line = lineText(ln);
        int lineDelta = 0;
        if (outdent) {
            if (line.startsWith(QLatin1Char('\t'))) {
                rebuilt.append(QStringView(line).mid(1));
                lineDelta = -1;
                changed = true;
            } else {
                int spaces = 0;
                while (spaces < width && spaces < line.size() && line.at(spaces) == QLatin1Char(' ')) {
                    ++spaces;
                }
                if (spaces > 0) {
                    rebuilt.append(QStringView(line).mid(spaces));
                    lineDelta = -spaces;
                    changed = true;
                } else {
                    rebuilt.append(line);
                }
            }
        } else {
            rebuilt.append(QLatin1Char('\t'));
            rebuilt.append(line);
            lineDelta = 1;
            changed = true;
        }
        if (ln == startPos.line) {
            firstLineDelta = lineDelta;
        }
        totalDelta += lineDelta;
    }

    if (!changed) {
        return false;
    }

    if (!replaceRange(blockStartOffset, blockEndOffset, rebuilt, clampedCursor, clampedAnchor, false)) {
        return false;
    }

    const int endLineNewStart = offsetForLine(endPos.line);
    const auto adjustOffset = [&](int offset) {
        if (offset == selStart) {
            return std::max(blockStartOffset, offset + firstLineDelta);
        }
        return std::max(endLineNewStart, offset + totalDelta);
    };
    const int nextCursor = std::clamp(adjustOffset(clampedCursor), 0, m_totalLength);
    const int nextAnchor =
        (clampedCursor == clampedAnchor) ? nextCursor : std::clamp(adjustOffset(clampedAnchor), 0, m_totalLength);

    if (!m_undoStack.empty()) {
        m_undoStack.back().cursorAfter = nextCursor;
        m_undoStack.back().anchorAfter = nextAnchor;
    }
    if (newCursorOut) {
        *newCursorOut = nextCursor;
    }
    if (newAnchorOut) {
        *newAnchorOut = nextAnchor;
    }
    return true;
}

bool TextBuffer::undo(int *cursorOut, int *anchorOut)
{
    if (m_undoStack.empty()) {
        return false;
    }
    EditOp op = std::move(m_undoStack.back());
    m_undoStack.pop_back();
    m_undoBytes = std::max<qint64>(0, m_undoBytes - editOpBytes(op));
    applyMutation(op.startOffset, int(op.insertedText.size()), op.removedText);
    m_currentStateId = op.stateBefore;
    if (cursorOut) {
        *cursorOut = std::clamp(op.cursorBefore, 0, m_totalLength);
    }
    if (anchorOut) {
        *anchorOut = std::clamp(op.anchorBefore, 0, m_totalLength);
    }
    m_redoStack.push_back(std::move(op));
    return true;
}

bool TextBuffer::redo(int *cursorOut, int *anchorOut)
{
    if (m_redoStack.empty()) {
        return false;
    }
    EditOp op = std::move(m_redoStack.back());
    m_redoStack.pop_back();
    applyMutation(op.startOffset, int(op.removedText.size()), op.insertedText);
    m_currentStateId = op.stateAfter;
    if (cursorOut) {
        *cursorOut = std::clamp(op.cursorAfter, 0, m_totalLength);
    }
    if (anchorOut) {
        *anchorOut = std::clamp(op.anchorAfter, 0, m_totalLength);
    }
    m_undoBytes += editOpBytes(op);
    m_undoStack.push_back(std::move(op));
    trimUndoHistory();
    return true;
}

void TextBuffer::clearHistory()
{
    m_undoStack.clear();
    m_redoStack.clear();
    m_undoBytes = 0;
}

void TextBuffer::breakUndoCoalescing()
{
    if (!m_undoStack.empty()) {
        m_undoStack.back().coalesceable = false;
    }
}
