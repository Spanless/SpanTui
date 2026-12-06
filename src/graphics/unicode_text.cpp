#include "graphics/unicode_text.h"

#include <QChar>
#include <QTextBoundaryFinder>

#include <algorithm>
#include <cmath>

namespace span::graphics::unicode {

namespace {

constexpr qreal kSpanDuplicateEpsilon = 0.01;

bool isEastAsianWide(char32_t cp) noexcept
{
    if (cp < 0x1100u) return false;
    return (cp <= 0x115Fu) || cp == 0x2329u || cp == 0x232Au || (cp >= 0x2E80u && cp <= 0xA4CFu && cp != 0x303Fu)
        || (cp >= 0xAC00u && cp <= 0xD7A3u) || (cp >= 0xF900u && cp <= 0xFAFFu) || (cp >= 0xFE10u && cp <= 0xFE19u)
        || (cp >= 0xFE30u && cp <= 0xFE6Fu) || (cp >= 0xFF00u && cp <= 0xFF60u) || (cp >= 0xFFE0u && cp <= 0xFFE6u)
        || (cp >= 0x1F300u && cp <= 0x1FAFFu) || (cp >= 0x20000u && cp <= 0x3FFFDu);
}

bool isRtlCodepoint(char32_t cp) noexcept
{
    if (cp < 0x0590u) return false;
    const QChar::Direction dir = QChar::direction(cp);
    return dir == QChar::DirR || dir == QChar::DirAL || dir == QChar::DirRLE || dir == QChar::DirRLO
        || dir == QChar::DirRLI;
}

} // namespace

int codepointWidth(char32_t cp) noexcept
{
    if (cp >= 0x20u && cp < 0x7Fu) return 1;
    if (cp == 0u || cp < 0x20u || (cp >= 0x7Fu && cp < 0xA0u) || cp == 0xADu) return 0;
    if (cp >= 0x0300u) {
        const QChar::Category cat = QChar::category(cp);
        if (cat == QChar::Mark_NonSpacing || cat == QChar::Mark_Enclosing || cat == QChar::Other_Format) return 0;
        if ((cp >= 0xFE00u && cp <= 0xFE0Fu) || (cp >= 0xE0100u && cp <= 0xE01EFu)) return 0;
    }
    return isEastAsianWide(cp) ? 2 : 1;
}

int displayColumns(QStringView text, int tabWidth) noexcept
{
    const int width = std::max(1, tabWidth);
    int columns = 0;
    const qsizetype size = text.size();
    for (qsizetype i = 0; i < size; ++i) {
        const char16_t unit = text.at(i).unicode();
        if (unit < 0x80u) {
            if (unit == u'\t') {
                columns += width - (columns % width);
            } else if (unit >= 0x20u && unit < 0x7Fu) {
                ++columns;
            }
            continue;
        }
        char32_t cp = unit;
        if (QChar::isHighSurrogate(unit) && i + 1 < size && QChar::isLowSurrogate(text.at(i + 1).unicode())) {
            cp = QChar::surrogateToUcs4(unit, text.at(++i).unicode());
        }
        columns += codepointWidth(cp);
    }
    return columns;
}

bool containsRtl(QStringView text) noexcept
{
    const qsizetype size = text.size();
    for (qsizetype i = 0; i < size; ++i) {
        const char16_t unit = text.at(i).unicode();
        if (unit < 0x0590u) continue;
        char32_t cp = unit;
        if (QChar::isHighSurrogate(unit) && i + 1 < size && QChar::isLowSurrogate(text.at(i + 1).unicode())) {
            cp = QChar::surrogateToUcs4(unit, text.at(++i).unicode());
        }
        if (isRtlCodepoint(cp)) return true;
    }
    return false;
}

QVarLengthArray<std::pair<qreal, qreal>, 4> visualSelectionSpans(const QTextLine &line, QStringView text, int startCol,
                                                                 int endCol)
{
    QVarLengthArray<std::pair<qreal, qreal>, 4> spans;
    const int len = int(text.size());
    const int s = std::clamp(startCol, 0, len);
    const int e = std::clamp(endCol, s, len);
    if (e <= s || !line.isValid()) return spans;

    if (!containsRtl(text)) {
        const qreal x1 = line.cursorToX(s);
        const qreal x2 = line.cursorToX(e);
        const qreal lo = std::min(x1, x2);
        const qreal hi = std::max(x1, x2);
        if (hi > lo) spans.push_back({lo, hi});
        return spans;
    }

    QVarLengthArray<std::pair<qreal, qreal>, 8> raw;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.setPosition(s);
    int col = s;
    while (col < e) {
        const int found = finder.toNextBoundary();
        const int next = std::min(e, found > col ? found : (col + 1));
        if (next <= col) break;
        int pos = col;
        while (pos < next) {
            const int step =
                (pos + 1 < next && text.at(pos).isHighSurrogate() && text.at(pos + 1).isLowSurrogate()) ? 2 : 1;
            const qreal a = line.cursorToX(pos, QTextLine::Leading);
            const qreal b = line.cursorToX(pos, QTextLine::Trailing);
            const qreal lo = std::min(a, b);
            const qreal hi = std::max(a, b);
            if (hi > lo
                && (raw.isEmpty() || std::abs(raw.back().first - lo) > kSpanDuplicateEpsilon
                    || std::abs(raw.back().second - hi) > kSpanDuplicateEpsilon)) {
                raw.push_back({lo, hi});
            }
            pos += step;
        }
        col = next;
        if (finder.position() != col) {
            finder.setPosition(col);
        }
    }
    if (raw.isEmpty()) {
        const qreal x1 = line.cursorToX(s);
        const qreal x2 = line.cursorToX(e);
        const qreal lo = std::min(x1, x2);
        const qreal hi = std::max(x1, x2);
        if (hi > lo) spans.push_back({lo, hi});
        return spans;
    }

    std::sort(raw.begin(), raw.end(), [](const auto &l, const auto &r) { return l.first < r.first; });
    spans.push_back(raw.first());
    for (qsizetype i = 1; i < raw.size(); ++i) {
        if (raw[i].first <= spans.back().second + 0.5) {
            spans.back().second = std::max(spans.back().second, raw[i].second);
        } else {
            spans.push_back(raw[i]);
        }
    }
    return spans;
}

int previousGraphemeOffset(QStringView text, int index)
{
    const int len = int(text.size());
    const int pos = std::clamp(index, 0, len);
    if (pos <= 0) return 0;
    const char16_t prev = text.at(pos - 1).unicode();
    if (prev >= 0x20u && prev < 0x7Fu && (pos == 1 || text.at(pos - 2).unicode() < 0x80u)) {
        return pos - 1;
    }
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.setPosition(pos);
    const int found = finder.toPreviousBoundary();
    return found >= 0 ? found : (pos - 1);
}

int nextGraphemeOffset(QStringView text, int index)
{
    const int len = int(text.size());
    const int pos = std::clamp(index, 0, len);
    if (pos >= len) return len;
    const char16_t curr = text.at(pos).unicode();
    if (curr >= 0x20u && curr < 0x7Fu && (pos + 1 == len || text.at(pos + 1).unicode() < 0x80u)) {
        return pos + 1;
    }
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.setPosition(pos);
    const int found = finder.toNextBoundary();
    return found >= 0 ? found : (pos + 1);
}

int clampSurrogateBoundary(QStringView text, int index) noexcept
{
    int result = std::clamp(index, 0, int(text.size()));
    if (result > 0 && result < text.size() && text.at(result - 1).isHighSurrogate()
        && text.at(result).isLowSurrogate()) {
        ++result;
    }
    return result;
}

} // namespace span::graphics::unicode
