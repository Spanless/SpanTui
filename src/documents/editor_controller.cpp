#include "documents/editor_controller.h"

#include <QRegularExpression>

#include <algorithm>

namespace {

constexpr int kGitDiffDebounceMs = 180;
constexpr int kDiffLookahead = 64;
constexpr int kMaxSearchMatches = 10000;
constexpr int kMaxRegexSteps = 50000;

bool isWordChar(QChar ch)
{
    return ch.isLetterOrNumber() || ch == QLatin1Char('_');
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
    QString cleanText = text;
    cleanText.remove(QLatin1Char('\r'));
    // Cleared documents keep no rows, so matching text must still repopulate.
    if (m_hasDocument && m_buffer.toText() == cleanText) {
        return;
    }
    m_buffer.setText(cleanText);
    m_hasDocument = true;
    m_cursorOffset = std::clamp(m_cursorOffset, 0, m_buffer.totalLength());
    m_selectionAnchor = m_cursorOffset;
    syncCursorMetrics(true);
    if (!m_searchQuery.isEmpty()) {
        rerunSearch();
    }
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
    emit repaintRequested();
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
    emit repaintRequested();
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
    emit repaintRequested();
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
    emit repaintRequested();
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
    emit repaintRequested();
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
    if (m_hasBase) {
        m_gitDiffTimer.start();
    }
    emit undoStateChanged();
    emit documentMetricsChanged();
    emit contentEdited(m_buffer.toText(), m_cursorOffset);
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
    QString clean = text;
    clean.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    clean.replace(QLatin1Char('\r'), QLatin1Char('\n'));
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
        from = byWord ? previousWordOffset(from) : (from - 1);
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
        to = byWord ? nextWordOffset(to) : (to + 1);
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
    const int target = byWord ? previousWordOffset(m_cursorOffset) : std::max(0, m_cursorOffset - 1);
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
    const int target = byWord ? nextWordOffset(m_cursorOffset) : std::min(m_buffer.totalLength(), m_cursorOffset + 1);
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
    const int nextOffset = m_buffer.offsetForPosition(targetLine, m_preferredColumn);
    const int nextAnchor = select ? m_selectionAnchor : nextOffset;
    if (nextOffset != m_cursorOffset || nextAnchor != m_selectionAnchor) {
        m_cursorOffset = nextOffset;
        m_selectionAnchor = nextAnchor;
        syncCursorMetrics(false);
        emit repaintRequested();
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
        const QString fullText = m_buffer.toText();
        if (!m_searchRegex && !m_searchWholeWord) {
            const Qt::CaseSensitivity cs = m_searchCaseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
            qsizetype pos = 0;
            while (pos <= fullText.size() && m_matches.size() < kMaxSearchMatches) {
                const qsizetype found = fullText.indexOf(m_searchQuery, pos, cs);
                if (found < 0) {
                    break;
                }
                m_matches.push_back({int(found), int(found + m_searchQuery.size())});
                pos = found + std::max<qsizetype>(1, m_searchQuery.size());
            }
        } else {
            QRegularExpression expression(m_searchRegex ? m_searchQuery : QRegularExpression::escape(m_searchQuery));
            QRegularExpression::PatternOptions options = QRegularExpression::UseUnicodePropertiesOption;
            if (!m_searchCaseSensitive) {
                options |= QRegularExpression::CaseInsensitiveOption;
            }
            expression.setPatternOptions(options);
            if (m_searchWholeWord) {
                expression.setPattern(QStringLiteral("\\b(?:%1)\\b").arg(expression.pattern()));
            }
            m_searchValid = expression.isValid();
            if (m_searchValid) {
                auto iterator = expression.globalMatch(fullText);
                int steps = 0;
                while (iterator.hasNext() && m_matches.size() < kMaxSearchMatches && ++steps < kMaxRegexSteps) {
                    const auto match = iterator.next();
                    if (match.capturedLength() > 0) {
                        m_matches.push_back({int(match.capturedStart()), int(match.capturedEnd())});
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
    if (backwards) {
        for (int i = int(m_matches.size()) - 1; i >= 0; --i) {
            if (m_matches.at(i).first < cursorPosition) {
                chosen = m_matches.at(i);
                break;
            }
        }
    } else {
        for (const auto &match : m_matches) {
            if (cursorPosition < 0 || match.first > cursorPosition) {
                chosen = match;
                break;
            }
        }
    }
    return {{QStringLiteral("start"), chosen.first}, {QStringLiteral("end"), chosen.second}};
}

bool EditorController::stepSearch(bool backwards)
{
    if (m_matches.isEmpty()) {
        return false;
    }
    const int anchor =
        backwards ? std::min(m_cursorOffset, m_selectionAnchor) : std::min(m_cursorOffset, m_selectionAnchor);
    int chosenIndex = backwards ? int(m_matches.size()) - 1 : 0;
    if (backwards) {
        for (int i = int(m_matches.size()) - 1; i >= 0; --i) {
            if (m_matches.at(i).first < anchor) {
                chosenIndex = i;
                break;
            }
        }
    } else {
        for (int i = 0; i < m_matches.size(); ++i) {
            if (m_matches.at(i).first > anchor) {
                chosenIndex = i;
                break;
            }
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
    QString cleanText = text;
    cleanText.remove(QLatin1Char('\r'));
    m_hasBase = true;
    m_baseLines = cleanText.split(QLatin1Char('\n'));
    m_existsInHead = existsInHead;
    m_gitDiffTimer.start();
}

void EditorController::clearBaseContent()
{
    m_hasBase = false;
    m_baseLines.clear();
    m_existsInHead = false;
    m_gitDiffTimer.stop();
    const bool hadState =
        !m_gitStatuses.isEmpty() || !m_deletedBefore.isEmpty() || m_gitAddedCount != 0 || m_gitDeletedCount != 0;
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
    QHash<int, QString> gitLines;
    QSet<int> deletedBefore;
    int addedCount = 0;
    int deletedCount = 0;
    const int currentLines = m_buffer.lineCount();

    if (!m_existsInHead) {
        for (int line = 1; line <= currentLines; ++line) {
            gitLines.insert(line, QStringLiteral("added"));
        }
        addedCount = currentLines;
    } else {
        int oldIndex = 0;
        int newIndex = 0;
        while (oldIndex < m_baseLines.size() && newIndex < currentLines) {
            if (m_baseLines.at(oldIndex) == m_buffer.lineText(newIndex + 1)) {
                ++oldIndex;
                ++newIndex;
                continue;
            }
            int oldMatch = -1;
            int newMatch = -1;
            for (int step = 1; step <= kDiffLookahead && oldIndex + step < m_baseLines.size(); ++step) {
                if (m_baseLines.at(oldIndex + step) == m_buffer.lineText(newIndex + 1)) {
                    oldMatch = step;
                    break;
                }
            }
            for (int step = 1; step <= kDiffLookahead && newIndex + step < currentLines; ++step) {
                if (m_buffer.lineText(newIndex + step + 1) == m_baseLines.at(oldIndex)) {
                    newMatch = step;
                    break;
                }
            }
            if (oldMatch > 0 && (newMatch < 0 || oldMatch <= newMatch)) {
                deletedBefore.insert(newIndex + 1);
                deletedCount += oldMatch;
                oldIndex += oldMatch;
            } else if (newMatch > 0) {
                for (int step = 0; step < newMatch; ++step) {
                    gitLines.insert(newIndex + step + 1, QStringLiteral("added"));
                }
                addedCount += newMatch;
                newIndex += newMatch;
            } else {
                gitLines.insert(newIndex + 1, QStringLiteral("modified"));
                ++addedCount;
                ++deletedCount;
                ++oldIndex;
                ++newIndex;
            }
        }
        if (newIndex < currentLines) {
            addedCount += (currentLines - newIndex);
            while (newIndex < currentLines) {
                gitLines.insert(++newIndex, QStringLiteral("added"));
            }
        }
        if (oldIndex < m_baseLines.size()) {
            deletedCount += int(m_baseLines.size()) - oldIndex;
            deletedBefore.insert(std::max(1, std::min(newIndex + 1, currentLines)));
        }
    }

    if (gitLines == m_gitStatuses && deletedBefore == m_deletedBefore && addedCount == m_gitAddedCount
        && deletedCount == m_gitDeletedCount) {
        return;
    }
    m_gitStatuses = std::move(gitLines);
    m_deletedBefore = std::move(deletedBefore);
    m_gitAddedCount = addedCount;
    m_gitDeletedCount = deletedCount;
    emit gitDiffChanged();
    emit repaintRequested();
}
