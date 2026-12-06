#include "documents/editor_controller.h"

#include "graphics/unicode_text.h"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QMetaMethod>
#include <QRegularExpression>
#include <QtConcurrent>

#include <algorithm>
#include <limits>
#include <vector>

namespace {

constexpr int kGitDiffDebounceMs = 180;
constexpr int kDiffLookahead = 64;
constexpr int kMaxMyersEdits = 1024;
constexpr int kInitialMyersTraceReserve = 64;
constexpr int kMaxSearchMatches = 10000;
constexpr int kMaxRegexSteps = 50000;
constexpr int kRegexMatchLimit = 20000;
constexpr qsizetype kFullTextMatchLimitScale = 4;
constexpr qsizetype kFullTextRegexMatchLimitMin = 200000;
constexpr qsizetype kFullTextRegexMatchLimitMax = 4000000;
constexpr int kRegexDepthLimit = 1000;
constexpr qint64 kMaxSearchTimeMs = 150;
constexpr int kSearchTimeCheckStride = 64;
constexpr quint64 kFnvOffsetBasis = 14695981039346656037ULL;
constexpr quint64 kFnvPrime = 1099511628211ULL;

struct GitDiffResult {
    QHash<int, QString> gitLines;
    QSet<int> deletedBefore;
    int addedCount = 0;
    int deletedCount = 0;
};

bool isWordChar(QChar ch)
{
    return ch.isLetterOrNumber() || ch == QLatin1Char('_');
}

bool regexMayMatchAcrossLines(QStringView pattern)
{
    const qsizetype len = pattern.size();
    for (qsizetype i = 0; i < len; ++i) {
        const QChar ch = pattern.at(i);
        if (ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
            return true;
        }
        if (ch == QLatin1Char('[') && i + 1 < len && pattern.at(i + 1) == QLatin1Char('^')) {
            return true;
        }
        if (ch == QLatin1Char('(') && i + 1 < len && pattern.at(i + 1) == QLatin1Char('?')) {
            return true;
        }
        if (ch == QLatin1Char('\\') && i + 1 < len) {
            const QChar next = pattern.at(++i);
            switch (next.unicode()) {
            case 'A':
            case 'Z':
            case 'z':
            case 'G':
            case 'n':
            case 'r':
            case 's':
            case 'W':
            case 'D':
            case 'R':
            case 'v':
            case 'x':
            case 'u':
            case 'p':
            case 'P':
            case 'N':
            case 'C':
            case 'Q':
            case '0':
            case '1':
            case '2':
            case '3':
            case '4':
            case '5':
            case '6':
            case '7': return true;
            default: break;
            }
        }
    }
    return false;
}

quint64 hashLine(const QString &line) noexcept
{
    quint64 h = kFnvOffsetBasis;
    const ushort *data = reinterpret_cast<const ushort *>(line.constData());
    const qsizetype len = line.size();
    for (qsizetype i = 0; i < len; ++i) {
        h ^= quint64(data[i]);
        h *= kFnvPrime;
    }
    return h;
}

GitDiffResult computeGitDiff(const QStringList &baseLines, const QVector<QString> &currentLines)
{
    GitDiffResult result;
    const int oldTotal = int(baseLines.size());
    const int newTotal = int(currentLines.size());
    if (newTotal <= 0) {
        result.deletedCount = oldTotal;
        return result;
    }

    int prefix = 0;
    const int minLen = std::min(oldTotal, newTotal);
    while (prefix < minLen && baseLines.at(prefix) == currentLines.at(prefix)) {
        ++prefix;
    }
    int suffix = 0;
    while (suffix < (minLen - prefix)
           && baseLines.at(oldTotal - 1 - suffix) == currentLines.at(newTotal - 1 - suffix)) {
        ++suffix;
    }

    const int n = oldTotal - prefix - suffix;
    const int m = newTotal - prefix - suffix;
    if (n == 0 && m == 0) {
        return result;
    }
    if (n == 0) {
        for (int i = 0; i < m; ++i) {
            result.gitLines.insert(prefix + i + 1, QStringLiteral("added"));
        }
        result.addedCount = m;
        return result;
    }
    if (m == 0) {
        result.deletedBefore.insert(std::max(1, std::min(prefix + 1, newTotal)));
        result.deletedCount = n;
        return result;
    }

    std::vector<quint64> oldHashes(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        oldHashes[size_t(i)] = hashLine(baseLines.at(prefix + i));
    }
    std::vector<quint64> newHashes(static_cast<size_t>(m));
    for (int j = 0; j < m; ++j) {
        newHashes[size_t(j)] = hashLine(currentLines.at(prefix + j));
    }
    const auto linesEqual = [&](int i, int j) {
        return oldHashes[size_t(i)] == newHashes[size_t(j)] && baseLines.at(prefix + i) == currentLines.at(prefix + j);
    };

    const int maxD = std::min(n + m, kMaxMyersEdits);
    const int vOffset = maxD;
    std::vector<int> v(size_t(2 * maxD + 1), 0);
    std::vector<std::vector<int>> trace;
    trace.reserve(size_t(std::min(maxD, kInitialMyersTraceReserve)));
    int solvedD = -1;

    for (int d = 0; d <= maxD; ++d) {
        for (int k = -d; k <= d; k += 2) {
            int x = 0;
            if (d > 0) {
                if (k == -d || (k != d && v[size_t(k - 1 + vOffset)] < v[size_t(k + 1 + vOffset)])) {
                    x = v[size_t(k + 1 + vOffset)];
                } else {
                    x = v[size_t(k - 1 + vOffset)] + 1;
                }
            }
            int y = x - k;
            while (x < n && y < m && linesEqual(x, y)) {
                ++x;
                ++y;
            }
            v[size_t(k + vOffset)] = x;
            if (x == n && y == m) {
                solvedD = d;
                break;
            }
        }
        if (solvedD >= 0) {
            break;
        }
        std::vector<int> snap(size_t(d + 1));
        for (int k = -d; k <= d; k += 2) {
            snap[size_t((k + d) / 2)] = v[size_t(k + vOffset)];
        }
        trace.push_back(std::move(snap));
    }

    if (solvedD >= 0) {
        enum class EditKind : uchar { Equal, Delete, Insert };
        std::vector<EditKind> ops;
        ops.reserve(size_t(n + m));
        int x = n;
        int y = m;
        for (int d = solvedD; d > 0; --d) {
            const std::vector<int> &prev = trace[size_t(d - 1)];
            const int k = x - y;
            int prevK = 0;
            if (k == -d || (k != d && prev[size_t((k - 1 + (d - 1)) / 2)] < prev[size_t((k + 1 + (d - 1)) / 2)])) {
                prevK = k + 1;
            } else {
                prevK = k - 1;
            }
            const int prevX = prev[size_t((prevK + (d - 1)) / 2)];
            const int prevY = prevX - prevK;
            while (x > prevX && y > prevY) {
                ops.push_back(EditKind::Equal);
                --x;
                --y;
            }
            if (x == prevX) {
                ops.push_back(EditKind::Insert);
                --y;
            } else {
                ops.push_back(EditKind::Delete);
                --x;
            }
        }
        while (x > 0 && y > 0) {
            ops.push_back(EditKind::Equal);
            --x;
            --y;
        }
        std::reverse(ops.begin(), ops.end());

        int newIndex = prefix;
        size_t idx = 0;
        while (idx < ops.size()) {
            if (ops[idx] == EditKind::Equal) {
                ++newIndex;
                ++idx;
                continue;
            }
            int delCount = 0;
            int insCount = 0;
            while (idx < ops.size() && ops[idx] != EditKind::Equal) {
                if (ops[idx] == EditKind::Delete) {
                    ++delCount;
                } else {
                    ++insCount;
                }
                ++idx;
            }
            const int modifiedCount = std::min(delCount, insCount);
            for (int i = 0; i < modifiedCount; ++i) {
                result.gitLines.insert(newIndex + i + 1, QStringLiteral("modified"));
            }
            for (int i = modifiedCount; i < insCount; ++i) {
                result.gitLines.insert(newIndex + i + 1, QStringLiteral("added"));
            }
            if (delCount > insCount) {
                result.deletedBefore.insert(std::max(1, std::min(newIndex + insCount + 1, newTotal)));
            }
            result.addedCount += insCount;
            result.deletedCount += delCount;
            newIndex += insCount;
        }
        return result;
    }

    int oldIdx = 0;
    int newIdx = 0;
    while (oldIdx < n && newIdx < m) {
        if (linesEqual(oldIdx, newIdx)) {
            ++oldIdx;
            ++newIdx;
            continue;
        }
        int oldMatch = -1;
        int newMatch = -1;
        for (int step = 1; step <= kDiffLookahead && oldIdx + step < n; ++step) {
            if (linesEqual(oldIdx + step, newIdx)) {
                oldMatch = step;
                break;
            }
        }
        for (int step = 1; step <= kDiffLookahead && newIdx + step < m; ++step) {
            if (linesEqual(oldIdx, newIdx + step)) {
                newMatch = step;
                break;
            }
        }
        if (oldMatch > 0 && (newMatch < 0 || oldMatch <= newMatch)) {
            result.deletedBefore.insert(prefix + newIdx + 1);
            result.deletedCount += oldMatch;
            oldIdx += oldMatch;
        } else if (newMatch > 0) {
            for (int step = 0; step < newMatch; ++step) {
                result.gitLines.insert(prefix + newIdx + step + 1, QStringLiteral("added"));
            }
            result.addedCount += newMatch;
            newIdx += newMatch;
        } else {
            result.gitLines.insert(prefix + newIdx + 1, QStringLiteral("modified"));
            ++result.addedCount;
            ++result.deletedCount;
            ++oldIdx;
            ++newIdx;
        }
    }
    if (newIdx < m) {
        result.addedCount += (m - newIdx);
        while (newIdx < m) {
            result.gitLines.insert(prefix + (++newIdx), QStringLiteral("added"));
        }
    }
    if (oldIdx < n) {
        result.deletedCount += (n - oldIdx);
        result.deletedBefore.insert(std::max(1, std::min(prefix + newIdx + 1, newTotal)));
    }
    return result;
}
}

EditorController::EditorController(QObject *parent) : QObject(parent)
{
    m_gitDiffTimer.setSingleShot(true);
    m_gitDiffTimer.setInterval(kGitDiffDebounceMs);
    connect(&m_gitDiffTimer, &QTimer::timeout, this, &EditorController::rebuildGitLines);
}

int EditorController::cursorLine() const
{
    return m_cursorLine;
}

int EditorController::cursorColumn() const
{
    return m_cursorColumn;
}

int EditorController::selectionLength() const
{
    return m_selectionLength;
}

bool EditorController::hasSelection() const
{
    return m_cursorOffset != m_selectionAnchor;
}

int EditorController::matchCount() const
{
    return int(m_matches.size());
}

bool EditorController::searchValid() const
{
    return m_searchValid;
}

int EditorController::lineCount() const
{
    return m_hasDocument ? m_buffer.lineCount() : 0;
}

int EditorController::maxColumns() const
{
    return m_hasDocument ? m_buffer.maxColumns(m_tabWidth) : 0;
}

void EditorController::setTabWidth(int width)
{
    const int clamped = std::clamp(width, 1, 8);
    if (m_tabWidth == clamped) {
        return;
    }
    m_tabWidth = clamped;
    emit tabWidthChanged();
    emit documentMetricsChanged();
    emit repaintRequested();
}

void EditorController::setReadOnly(bool readOnly)
{
    if (m_readOnly == readOnly) {
        return;
    }
    m_readOnly = readOnly;
    emit readOnlyChanged();
    emit repaintRequested();
}

void EditorController::setText(const QString &text)
{
    const QString cleanText = TextBuffer::normalizeLineEndings(text);
    // Cleared documents keep no rows, so matching text must still repopulate.
    if (m_hasDocument && m_buffer.equalsText(cleanText)) {
        return;
    }
    m_documentId = 0;
    m_documentRevision = -1;
    m_buffer.setText(cleanText);
    m_hasDocument = true;
    m_cursorOffset = std::clamp(m_cursorOffset, 0, m_buffer.totalLength());
    m_selectionAnchor = m_cursorOffset;
    syncCursorMetrics(true);
    if (!m_searchQuery.isEmpty()) {
        rerunSearch();
    }
    ++m_gitDiffGeneration;
    if (m_hasBase) {
        m_gitDiffTimer.start();
    }
    emit undoStateChanged();
    emit documentMetricsChanged();
    emit repaintRequested();
}

void EditorController::loadDocument(const QString &text, int cursorOffset, qulonglong documentId, int documentRevision,
                                    bool isClean)
{
    m_buffer.setText(text);
    if (isClean) {
        m_buffer.markClean();
    } else {
        m_buffer.invalidateCleanState();
    }
    m_hasDocument = true;
    m_documentId = documentId;
    m_documentRevision = documentRevision;
    m_cursorOffset = std::clamp(cursorOffset, 0, m_buffer.totalLength());
    m_selectionAnchor = m_cursorOffset;
    syncCursorMetrics(true);
    if (!m_searchQuery.isEmpty()) {
        rerunSearch();
    }
    ++m_gitDiffGeneration;
    if (m_hasBase) {
        m_gitDiffTimer.start();
    }
    emit undoStateChanged();
    emit documentMetricsChanged();
    emit repaintRequested();
}

QString EditorController::text() const
{
    return m_hasDocument ? m_buffer.toText() : QString();
}

void EditorController::clearDocument()
{
    clearBaseContent();
    const bool hadDocument = m_hasDocument;
    m_hasDocument = false;
    m_documentId = 0;
    m_documentRevision = -1;
    m_buffer.clear();
    m_cursorOffset = 0;
    m_selectionAnchor = 0;
    syncCursorMetrics(true);
    if (!m_searchQuery.isEmpty()) {
        rerunSearch();
    }
    if (hadDocument) {
        emit undoStateChanged();
        emit documentMetricsChanged();
        emit repaintRequested();
    }
}

QString EditorController::lineText(int oneBasedLine) const
{
    return m_hasDocument ? m_buffer.lineText(oneBasedLine) : QString();
}

QString EditorController::gitStatusAt(int oneBasedLine) const
{
    if (m_gitAllAdded) {
        return (m_hasDocument && oneBasedLine >= 1 && oneBasedLine <= m_buffer.lineCount()) ? QStringLiteral("added")
                                                                                            : QString();
    }
    return m_gitStatuses.value(oneBasedLine);
}

bool EditorController::deletionBeforeAt(int oneBasedLine) const
{
    return m_deletedBefore.contains(oneBasedLine);
}

void EditorController::syncCursorMetrics(bool resetPreferredColumn)
{
    const TextPosition pos = m_hasDocument ? m_buffer.positionForOffset(m_cursorOffset) : TextPosition{1, 1};
    const int selLen = std::abs(m_cursorOffset - m_selectionAnchor);
    if (resetPreferredColumn) {
        m_preferredColumn = -1;
    }
    if (pos.line == m_cursorLine && pos.column == m_cursorColumn && selLen == m_selectionLength) {
        return;
    }
    m_cursorLine = pos.line;
    m_cursorColumn = pos.column;
    m_selectionLength = selLen;
    emit cursorInfoChanged();
}

void EditorController::setCursorInfo(int line, int column, int selectionLength)
{
    line = std::max(1, line);
    column = std::max(1, column);
    selectionLength = std::max(0, selectionLength);
    if (m_hasDocument) {
        const int clampedOffset = m_buffer.offsetForPosition(line, column);
        m_cursorOffset = clampedOffset;
        m_selectionAnchor = std::clamp(clampedOffset + selectionLength, 0, m_buffer.totalLength());
    }
    if (line == m_cursorLine && column == m_cursorColumn && selectionLength == m_selectionLength) {
        return;
    }
    m_cursorLine = line;
    m_cursorColumn = column;
    m_selectionLength = selectionLength;
    emit cursorInfoChanged();
    emit cursorVisualChanged();
}

void EditorController::setCursorOffset(int offset, bool keepAnchor)
{
    const int clamped = m_hasDocument ? std::clamp(offset, 0, m_buffer.totalLength()) : 0;
    const int nextAnchor = keepAnchor ? m_selectionAnchor : clamped;
    if (clamped == m_cursorOffset && nextAnchor == m_selectionAnchor) {
        return;
    }
    m_cursorOffset = clamped;
    m_selectionAnchor = nextAnchor;
    syncCursorMetrics(true);
    emit cursorVisualChanged();
}

void EditorController::setSelection(int anchorOffset, int cursorOffset)
{
    const int total = m_hasDocument ? m_buffer.totalLength() : 0;
    const int clampedAnchor = std::clamp(anchorOffset, 0, total);
    const int clampedCursor = std::clamp(cursorOffset, 0, total);
    if (clampedAnchor == m_selectionAnchor && clampedCursor == m_cursorOffset) {
        return;
    }
    m_selectionAnchor = clampedAnchor;
    m_cursorOffset = clampedCursor;
    syncCursorMetrics(true);
    emit cursorVisualChanged();
}

void EditorController::setCursorPosition(int oneBasedLine, int oneBasedColumn, bool keepAnchor)
{
    if (!m_hasDocument) {
        return;
    }
    setCursorOffset(m_buffer.offsetForPosition(oneBasedLine, oneBasedColumn), keepAnchor);
}

void EditorController::selectAll()
{
    if (!m_hasDocument) {
        return;
    }
    m_selectionAnchor = 0;
    m_cursorOffset = m_buffer.totalLength();
    syncCursorMetrics(true);
    emit cursorVisualChanged();
}

void EditorController::selectWordAt(int offset)
{
    if (!m_hasDocument) {
        return;
    }
    const int clamped = std::clamp(offset, 0, m_buffer.totalLength());
    const TextPosition pos = m_buffer.positionForOffset(clamped);
    const QString line = m_buffer.lineText(pos.line);
    if (line.isEmpty()) {
        setCursorOffset(clamped, false);
        return;
    }
    int idx = std::clamp(pos.column - 1, 0, int(line.size()) - 1);
    const QChar pivot = line.at(idx);
    const auto sameClass = [pivot](QChar ch) {
        if (isWordChar(pivot)) {
            return isWordChar(ch);
        }
        if (pivot.isSpace()) {
            return ch.isSpace();
        }
        return !isWordChar(ch) && !ch.isSpace();
    };
    int startCol = idx;
    while (startCol > 0 && sameClass(line.at(startCol - 1))) {
        --startCol;
    }
    int endCol = idx + 1;
    while (endCol < line.size() && sameClass(line.at(endCol))) {
        ++endCol;
    }
    const int lineStart = m_buffer.offsetForLine(pos.line);
    m_selectionAnchor = lineStart + startCol;
    m_cursorOffset = lineStart + endCol;
    syncCursorMetrics(true);
    emit cursorVisualChanged();
}

void EditorController::selectLineAt(int oneBasedLine)
{
    if (!m_hasDocument) {
        return;
    }
    const int clampedLine = std::clamp(oneBasedLine, 1, m_buffer.lineCount());
    const int start = m_buffer.offsetForLine(clampedLine);
    const int end =
        (clampedLine < m_buffer.lineCount()) ? m_buffer.offsetForLine(clampedLine + 1) : m_buffer.totalLength();
    m_selectionAnchor = start;
    m_cursorOffset = end;
    syncCursorMetrics(true);
    emit cursorVisualChanged();
}

QString EditorController::selectedText() const
{
    if (!m_hasDocument || m_cursorOffset == m_selectionAnchor) {
        return {};
    }
    return m_buffer.slice(std::min(m_cursorOffset, m_selectionAnchor), std::max(m_cursorOffset, m_selectionAnchor));
}

QString EditorController::copySelectionOrLine() const
{
    if (!m_hasDocument) {
        return {};
    }
    if (hasSelection()) {
        return selectedText();
    }
    return m_buffer.lineText(m_cursorLine);
}

void EditorController::finishMutation(int nextCursor, int nextAnchor)
{
    m_cursorOffset = std::clamp(nextCursor, 0, m_buffer.totalLength());
    m_selectionAnchor = std::clamp(nextAnchor, 0, m_buffer.totalLength());
    syncCursorMetrics(true);
    if (!m_searchQuery.isEmpty()) {
        rerunSearch();
    }
    ++m_gitDiffGeneration;
    if (m_hasBase) {
        m_gitDiffTimer.start();
    }
    emit undoStateChanged();
    emit documentMetricsChanged();
    emit documentMutated(m_cursorOffset);
    static const QMetaMethod contentEditedSignal = QMetaMethod::fromSignal(&EditorController::contentEdited);
    if (isSignalConnected(contentEditedSignal)) {
        emit contentEdited(m_buffer.toText(), m_cursorOffset);
    }
    emit scrollToCursorRequested();
    emit repaintRequested();
}

bool EditorController::insertText(const QString &text, bool allowCoalesce)
{
    if (!m_hasDocument) {
        return false;
    }
    if (m_readOnly) {
        emit readOnlyRejected();
        return false;
    }
    const int from = std::min(m_cursorOffset, m_selectionAnchor);
    const int to = std::max(m_cursorOffset, m_selectionAnchor);
    const QString clean = TextBuffer::normalizeLineEndings(text);
    if (!m_buffer.replaceRange(from, to, clean, m_cursorOffset, m_selectionAnchor, allowCoalesce)) {
        return false;
    }
    const int nextPos = from + int(clean.size());
    finishMutation(nextPos, nextPos);
    return true;
}

bool EditorController::insertNewline()
{
    if (!m_hasDocument) {
        return false;
    }
    if (m_readOnly) {
        emit readOnlyRejected();
        return false;
    }
    int nextCursor = m_cursorOffset;
    if (!m_buffer.insertNewlineAutoIndent(m_cursorOffset, m_selectionAnchor, &nextCursor)) {
        return false;
    }
    finishMutation(nextCursor, nextCursor);
    return true;
}

bool EditorController::indent(bool outdent)
{
    if (!m_hasDocument) {
        return false;
    }
    if (m_readOnly) {
        emit readOnlyRejected();
        return false;
    }
    int nextCursor = m_cursorOffset;
    int nextAnchor = m_selectionAnchor;
    if (!m_buffer.indentSelection(m_cursorOffset, m_selectionAnchor, outdent, m_tabWidth, &nextCursor, &nextAnchor)) {
        return false;
    }
    finishMutation(nextCursor, nextAnchor);
    return true;
}

int EditorController::previousGraphemeOffset(int offset) const
{
    if (offset <= 0) {
        return 0;
    }
    const TextPosition pos = m_buffer.positionForOffset(offset);
    if (pos.column <= 1) {
        return offset - 1;
    }
    const QString line = m_buffer.lineText(pos.line);
    const int prevCol = span::graphics::unicode::previousGraphemeOffset(line, pos.column - 1);
    return m_buffer.offsetForLine(pos.line) + prevCol;
}

int EditorController::nextGraphemeOffset(int offset) const
{
    const int total = m_buffer.totalLength();
    if (offset >= total) {
        return total;
    }
    const TextPosition pos = m_buffer.positionForOffset(offset);
    const QString line = m_buffer.lineText(pos.line);
    const int col = pos.column - 1;
    if (col >= line.size()) {
        return offset + 1;
    }
    const int nextCol = span::graphics::unicode::nextGraphemeOffset(line, col);
    return m_buffer.offsetForLine(pos.line) + nextCol;
}

int EditorController::previousWordOffset(int offset) const
{
    if (offset <= 0) {
        return 0;
    }
    const TextPosition pos = m_buffer.positionForOffset(offset);
    if (pos.column == 1) {
        return offset - 1;
    }
    const QString line = m_buffer.lineText(pos.line);
    int col = pos.column - 1;
    while (col > 0 && line.at(col - 1).isSpace()) {
        --col;
    }
    if (col > 0) {
        const bool word = isWordChar(line.at(col - 1));
        while (col > 0 && !line.at(col - 1).isSpace() && isWordChar(line.at(col - 1)) == word) {
            --col;
        }
    }
    return m_buffer.offsetForLine(pos.line) + col;
}

int EditorController::nextWordOffset(int offset) const
{
    if (offset >= m_buffer.totalLength()) {
        return m_buffer.totalLength();
    }
    const TextPosition pos = m_buffer.positionForOffset(offset);
    const QString line = m_buffer.lineText(pos.line);
    int col = pos.column - 1;
    if (col >= line.size()) {
        return offset + 1;
    }
    while (col < line.size() && line.at(col).isSpace()) {
        ++col;
    }
    if (col < line.size()) {
        const bool word = isWordChar(line.at(col));
        while (col < line.size() && !line.at(col).isSpace() && isWordChar(line.at(col)) == word) {
            ++col;
        }
    }
    return m_buffer.offsetForLine(pos.line) + col;
}

bool EditorController::deleteBackward(bool byWord)
{
    if (!m_hasDocument) {
        return false;
    }
    if (m_readOnly) {
        emit readOnlyRejected();
        return false;
    }
    int from = std::min(m_cursorOffset, m_selectionAnchor);
    int to = std::max(m_cursorOffset, m_selectionAnchor);
    if (from == to) {
        if (from <= 0) {
            return false;
        }
        from = byWord ? previousWordOffset(from) : previousGraphemeOffset(from);
    }
    if (!m_buffer.replaceRange(from, to, QString(), m_cursorOffset, m_selectionAnchor, false)) {
        return false;
    }
    finishMutation(from, from);
    return true;
}

bool EditorController::deleteForward(bool byWord)
{
    if (!m_hasDocument) {
        return false;
    }
    if (m_readOnly) {
        emit readOnlyRejected();
        return false;
    }
    int from = std::min(m_cursorOffset, m_selectionAnchor);
    int to = std::max(m_cursorOffset, m_selectionAnchor);
    if (from == to) {
        if (to >= m_buffer.totalLength()) {
            return false;
        }
        to = byWord ? nextWordOffset(to) : nextGraphemeOffset(to);
    }
    if (!m_buffer.replaceRange(from, to, QString(), m_cursorOffset, m_selectionAnchor, false)) {
        return false;
    }
    finishMutation(from, from);
    return true;
}

QString EditorController::cutSelection()
{
    if (!m_hasDocument || m_readOnly) {
        if (m_readOnly) {
            emit readOnlyRejected();
        }
        return {};
    }
    if (!hasSelection()) {
        selectLineAt(m_cursorLine);
    }
    const QString cutText = selectedText();
    if (cutText.isEmpty()) {
        return {};
    }
    const int from = std::min(m_cursorOffset, m_selectionAnchor);
    const int to = std::max(m_cursorOffset, m_selectionAnchor);
    if (!m_buffer.replaceRange(from, to, QString(), m_cursorOffset, m_selectionAnchor, false)) {
        return {};
    }
    finishMutation(from, from);
    return cutText;
}

bool EditorController::undo()
{
    if (!m_hasDocument || m_readOnly) {
        if (m_readOnly) {
            emit readOnlyRejected();
        }
        return false;
    }
    int nextCursor = m_cursorOffset;
    int nextAnchor = m_selectionAnchor;
    if (!m_buffer.undo(&nextCursor, &nextAnchor)) {
        return false;
    }
    finishMutation(nextCursor, nextAnchor);
    return true;
}

bool EditorController::redo()
{
    if (!m_hasDocument || m_readOnly) {
        if (m_readOnly) {
            emit readOnlyRejected();
        }
        return false;
    }
    int nextCursor = m_cursorOffset;
    int nextAnchor = m_selectionAnchor;
    if (!m_buffer.redo(&nextCursor, &nextAnchor)) {
        return false;
    }
    finishMutation(nextCursor, nextAnchor);
    return true;
}

void EditorController::moveCursorLeft(bool select, bool byWord)
{
    if (!m_hasDocument) {
        return;
    }
    if (!select && hasSelection()) {
        setCursorOffset(std::min(m_cursorOffset, m_selectionAnchor), false);
        emit scrollToCursorRequested();
        return;
    }
    const int target = byWord ? previousWordOffset(m_cursorOffset) : previousGraphemeOffset(m_cursorOffset);
    setCursorOffset(target, select);
    emit scrollToCursorRequested();
}

void EditorController::moveCursorRight(bool select, bool byWord)
{
    if (!m_hasDocument) {
        return;
    }
    if (!select && hasSelection()) {
        setCursorOffset(std::max(m_cursorOffset, m_selectionAnchor), false);
        emit scrollToCursorRequested();
        return;
    }
    const int target = byWord ? nextWordOffset(m_cursorOffset) : nextGraphemeOffset(m_cursorOffset);
    setCursorOffset(target, select);
    emit scrollToCursorRequested();
}

void EditorController::moveCursorVertical(int deltaLines, bool select)
{
    if (!m_hasDocument || deltaLines == 0) {
        return;
    }
    const TextPosition pos = m_buffer.positionForOffset(m_cursorOffset);
    if (m_preferredColumn < 0) {
        m_preferredColumn = pos.column;
    }
    const int targetLine = std::clamp(pos.line + deltaLines, 1, m_buffer.lineCount());
    const QString targetText = m_buffer.lineText(targetLine);
    const int targetCol = span::graphics::unicode::clampSurrogateBoundary(targetText, m_preferredColumn - 1);
    const int nextOffset = m_buffer.offsetForPosition(targetLine, targetCol + 1);
    const int nextAnchor = select ? m_selectionAnchor : nextOffset;
    if (nextOffset != m_cursorOffset || nextAnchor != m_selectionAnchor) {
        m_cursorOffset = nextOffset;
        m_selectionAnchor = nextAnchor;
        syncCursorMetrics(false);
        emit cursorVisualChanged();
    }
    emit scrollToCursorRequested();
}

void EditorController::moveCursorLineStart(bool select, bool smart)
{
    if (!m_hasDocument) {
        return;
    }
    const TextPosition pos = m_buffer.positionForOffset(m_cursorOffset);
    const QString line = m_buffer.lineText(pos.line);
    int firstNonSpace = 0;
    while (firstNonSpace < line.size() && line.at(firstNonSpace).isSpace()) {
        ++firstNonSpace;
    }
    const int targetCol =
        (smart && firstNonSpace < line.size() && (pos.column - 1) != firstNonSpace) ? (firstNonSpace + 1) : 1;
    setCursorPosition(pos.line, targetCol, select);
    emit scrollToCursorRequested();
}

void EditorController::moveCursorLineEnd(bool select)
{
    if (!m_hasDocument) {
        return;
    }
    const TextPosition pos = m_buffer.positionForOffset(m_cursorOffset);
    setCursorPosition(pos.line, m_buffer.lineLength(pos.line) + 1, select);
    emit scrollToCursorRequested();
}

void EditorController::moveCursorDocumentStart(bool select)
{
    if (!m_hasDocument) {
        return;
    }
    setCursorOffset(0, select);
    emit scrollToCursorRequested();
}

void EditorController::moveCursorDocumentEnd(bool select)
{
    if (!m_hasDocument) {
        return;
    }
    setCursorOffset(m_buffer.totalLength(), select);
    emit scrollToCursorRequested();
}

void EditorController::rerunSearch()
{
    m_matches.clear();
    m_currentMatchIndex = 0;
    m_searchValid = true;
    if (!m_searchQuery.isEmpty() && m_hasDocument) {
        QElapsedTimer budget;
        budget.start();
        if (!m_searchRegex && !m_searchWholeWord) {
            const Qt::CaseSensitivity cs = m_searchCaseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
            if (!m_searchQuery.contains(QLatin1Char('\n'))) {
                const QVector<QString> &lines = m_buffer.lines();
                int lineOffset = 0;
                const qsizetype queryLen = m_searchQuery.size();
                for (int row = 0; row < lines.size() && m_matches.size() < kMaxSearchMatches; ++row) {
                    const QString &line = lines.at(row);
                    qsizetype pos = 0;
                    while (pos <= line.size() && m_matches.size() < kMaxSearchMatches) {
                        const qsizetype found = line.indexOf(m_searchQuery, pos, cs);
                        if (found < 0) {
                            break;
                        }
                        m_matches.push_back({lineOffset + int(found), lineOffset + int(found + queryLen)});
                        pos = found + std::max<qsizetype>(1, queryLen);
                    }
                    lineOffset += int(line.size()) + 1;
                }
            } else {
                const QString fullText = m_buffer.toText();
                qsizetype pos = 0;
                while (pos <= fullText.size() && m_matches.size() < kMaxSearchMatches) {
                    const qsizetype found = fullText.indexOf(m_searchQuery, pos, cs);
                    if (found < 0) {
                        break;
                    }
                    m_matches.push_back({int(found), int(found + m_searchQuery.size())});
                    pos = found + std::max<qsizetype>(1, m_searchQuery.size());
                }
            }
        } else {
            QString pattern = m_searchRegex ? m_searchQuery : QRegularExpression::escape(m_searchQuery);
            if (m_searchWholeWord) {
                pattern = QStringLiteral("\\b(?:%1)\\b").arg(pattern);
            }
            QRegularExpression::PatternOptions options =
                QRegularExpression::UseUnicodePropertiesOption | QRegularExpression::MultilineOption;
            if (!m_searchCaseSensitive) {
                options |= QRegularExpression::CaseInsensitiveOption;
            }
            QRegularExpression expression(pattern, options);
            m_searchValid = expression.isValid();
            if (m_searchValid) {
                const bool singleLine = m_searchRegex ? !regexMayMatchAcrossLines(m_searchQuery)
                                                      : !m_searchQuery.contains(QLatin1Char('\n'));
                int steps = 0;
                if (singleLine) {
                    if (m_searchRegex) {
                        const QString bounded = QStringLiteral("(*LIMIT_MATCH=%1)(*LIMIT_DEPTH=%2)%3")
                                                    .arg(kRegexMatchLimit)
                                                    .arg(kRegexDepthLimit)
                                                    .arg(pattern);
                        QRegularExpression limited(bounded, options);
                        if (limited.isValid()) {
                            expression = std::move(limited);
                        }
                    }
                    const QVector<QString> &lines = m_buffer.lines();
                    int lineOffset = 0;
                    for (int row = 0;
                         row < lines.size() && m_matches.size() < kMaxSearchMatches && steps < kMaxRegexSteps; ++row) {
                        if ((row % kSearchTimeCheckStride) == 0 && budget.elapsed() >= kMaxSearchTimeMs) {
                            break;
                        }
                        const QString &line = lines.at(row);
                        auto iterator = expression.globalMatch(line);
                        while (iterator.hasNext() && m_matches.size() < kMaxSearchMatches && ++steps < kMaxRegexSteps) {
                            const auto match = iterator.next();
                            if (match.capturedLength() > 0) {
                                m_matches.push_back(
                                    {lineOffset + int(match.capturedStart()), lineOffset + int(match.capturedEnd())});
                            }
                            if ((steps % kSearchTimeCheckStride) == 0 && budget.elapsed() >= kMaxSearchTimeMs) {
                                steps = kMaxRegexSteps;
                                break;
                            }
                        }
                        lineOffset += int(line.size()) + 1;
                    }
                } else {
                    const QString fullText = m_buffer.toText();
                    if (m_searchRegex) {
                        const qsizetype matchLimit =
                            std::clamp<qsizetype>(fullText.size() * kFullTextMatchLimitScale,
                                                  kFullTextRegexMatchLimitMin, kFullTextRegexMatchLimitMax);
                        const QString bounded = QStringLiteral("(*LIMIT_MATCH=%1)(*LIMIT_DEPTH=%2)%3")
                                                    .arg(matchLimit)
                                                    .arg(kRegexDepthLimit)
                                                    .arg(pattern);
                        QRegularExpression limited(bounded, options);
                        if (limited.isValid()) {
                            expression = std::move(limited);
                        }
                    }
                    auto iterator = expression.globalMatch(fullText);
                    while (iterator.hasNext() && m_matches.size() < kMaxSearchMatches && ++steps < kMaxRegexSteps) {
                        const auto match = iterator.next();
                        if (match.capturedLength() > 0) {
                            m_matches.push_back({int(match.capturedStart()), int(match.capturedEnd())});
                        }
                        if ((steps % kSearchTimeCheckStride) == 0 && budget.elapsed() >= kMaxSearchTimeMs) {
                            break;
                        }
                    }
                }
            }
        }
    }
    emit searchChanged();
    emit repaintRequested();
}

void EditorController::setSearch(const QString &query, bool caseSensitive, bool wholeWord, bool regex)
{
    m_searchQuery = query;
    m_searchCaseSensitive = caseSensitive;
    m_searchWholeWord = wholeWord;
    m_searchRegex = regex;
    rerunSearch();
}

void EditorController::clearSearch()
{
    if (m_searchQuery.isEmpty() && m_matches.isEmpty() && m_searchValid) {
        return;
    }
    m_searchQuery.clear();
    m_matches.clear();
    m_currentMatchIndex = 0;
    m_searchValid = true;
    emit searchChanged();
    emit repaintRequested();
}

QVariantMap EditorController::nextMatch(int cursorPosition, bool backwards) const
{
    if (m_matches.isEmpty()) {
        return {};
    }
    QPair<int, int> chosen = backwards ? m_matches.last() : m_matches.first();
    const auto compareStart = [](const QPair<int, int> &m, int target) { return m.first < target; };
    if (backwards) {
        const auto it = std::lower_bound(m_matches.cbegin(), m_matches.cend(), cursorPosition, compareStart);
        if (it != m_matches.cbegin()) {
            chosen = *std::prev(it);
        }
    } else if (cursorPosition >= 0 && cursorPosition < std::numeric_limits<int>::max()) {
        const auto it = std::lower_bound(m_matches.cbegin(), m_matches.cend(), cursorPosition + 1, compareStart);
        if (it != m_matches.cend()) {
            chosen = *it;
        }
    }
    return {{QStringLiteral("start"), chosen.first}, {QStringLiteral("end"), chosen.second}};
}

bool EditorController::stepSearch(bool backwards)
{
    if (m_matches.isEmpty()) {
        return false;
    }
    const int anchor = std::min(m_cursorOffset, m_selectionAnchor);
    const auto compareStart = [](const QPair<int, int> &m, int target) { return m.first < target; };
    int chosenIndex = backwards ? int(m_matches.size()) - 1 : 0;
    if (backwards) {
        const auto it = std::lower_bound(m_matches.cbegin(), m_matches.cend(), anchor, compareStart);
        if (it != m_matches.cbegin()) {
            chosenIndex = int(std::distance(m_matches.cbegin(), it)) - 1;
        }
    } else if (anchor < std::numeric_limits<int>::max()) {
        const auto it = std::lower_bound(m_matches.cbegin(), m_matches.cend(), anchor + 1, compareStart);
        if (it != m_matches.cend()) {
            chosenIndex = int(std::distance(m_matches.cbegin(), it));
        }
    }
    const auto &chosen = m_matches.at(chosenIndex);
    m_currentMatchIndex = chosenIndex + 1;
    m_selectionAnchor = chosen.first;
    m_cursorOffset = chosen.second;
    syncCursorMetrics(true);
    emit searchChanged();
    emit scrollToCursorRequested();
    emit repaintRequested();
    return true;
}

int EditorController::offsetForLine(int oneBasedLine) const
{
    return m_hasDocument ? m_buffer.offsetForLine(oneBasedLine) : 0;
}

int EditorController::offsetForPosition(int oneBasedLine, int oneBasedColumn) const
{
    return m_hasDocument ? m_buffer.offsetForPosition(oneBasedLine, oneBasedColumn) : 0;
}

TextPosition EditorController::positionForOffset(int offset) const
{
    return m_hasDocument ? m_buffer.positionForOffset(offset) : TextPosition{1, 1};
}

int EditorController::goToLine(int oneBasedLine) const
{
    return offsetForLine(oneBasedLine);
}

int EditorController::lineForOffset(int offset) const
{
    return m_hasDocument ? m_buffer.lineForOffset(offset) : 1;
}

QVariantMap EditorController::highlightLines() const
{
    QVariantMap result;
    if (m_matches.isEmpty() || !m_hasDocument) {
        return result;
    }
    for (const auto &match : m_matches) {
        result.insert(QString::number(m_buffer.lineForOffset(match.first)), true);
    }
    return result;
}

void EditorController::setBaseContent(const QString &text, bool existsInHead)
{
    const QString cleanText = TextBuffer::normalizeLineEndings(text);
    m_hasBase = true;
    m_baseLines = existsInHead ? cleanText.split(QLatin1Char('\n')) : QStringList();
    m_existsInHead = existsInHead;
    ++m_gitDiffGeneration;
    m_gitDiffTimer.start();
}

void EditorController::clearBaseContent()
{
    m_hasBase = false;
    m_baseLines.clear();
    m_existsInHead = false;
    ++m_gitDiffGeneration;
    m_gitDiffTimer.stop();
    const bool hadState = m_gitAllAdded || !m_gitStatuses.isEmpty() || !m_deletedBefore.isEmpty()
        || m_gitAddedCount != 0 || m_gitDeletedCount != 0;
    m_gitAllAdded = false;
    m_gitStatuses.clear();
    m_deletedBefore.clear();
    m_gitAddedCount = 0;
    m_gitDeletedCount = 0;
    if (hadState) {
        emit gitDiffChanged();
        emit repaintRequested();
    }
}

void EditorController::rebuildGitLines()
{
    if (!m_hasBase || !m_hasDocument) {
        return;
    }
    const int currentLineCount = m_buffer.lineCount();
    const quint64 generation = ++m_gitDiffGeneration;

    if (!m_existsInHead) {
        const bool unchanged = m_gitAllAdded && m_gitStatuses.isEmpty() && m_deletedBefore.isEmpty()
            && m_gitAddedCount == currentLineCount && m_gitDeletedCount == 0;
        if (unchanged) {
            return;
        }
        m_gitAllAdded = true;
        m_gitStatuses.clear();
        m_deletedBefore.clear();
        m_gitAddedCount = currentLineCount;
        m_gitDeletedCount = 0;
        emit gitDiffChanged();
        emit repaintRequested();
        return;
    }

    const QStringList baseSnapshot = m_baseLines;
    const QVector<QString> currentSnapshot = m_buffer.lines();
    auto *watcher = new QFutureWatcher<GitDiffResult>(this);
    connect(watcher, &QFutureWatcher<GitDiffResult>::finished, this, [this, watcher, generation]() {
        GitDiffResult result = watcher->result();
        watcher->deleteLater();
        if (generation != m_gitDiffGeneration || !m_hasBase || !m_hasDocument || !m_existsInHead) {
            return;
        }
        if (!m_gitAllAdded && result.gitLines == m_gitStatuses && result.deletedBefore == m_deletedBefore
            && result.addedCount == m_gitAddedCount && result.deletedCount == m_gitDeletedCount) {
            return;
        }
        m_gitAllAdded = false;
        m_gitStatuses = std::move(result.gitLines);
        m_deletedBefore = std::move(result.deletedBefore);
        m_gitAddedCount = result.addedCount;
        m_gitDeletedCount = result.deletedCount;
        emit gitDiffChanged();
        emit repaintRequested();
    });
    watcher->setFuture(
        QtConcurrent::run([baseSnapshot, currentSnapshot]() { return computeGitDiff(baseSnapshot, currentSnapshot); }));
}
