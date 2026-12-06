#include "documents/markdown_gfm_adapter.h"

#include <QLatin1StringView>
#include <QStringView>
#include <QTextBlock>
#include <QTextDocument>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>

namespace {
constexpr qsizetype kMaximumTagLength = 8192;
constexpr qsizetype kMaximumHtmlFragmentLength = 1024 * 1024;
constexpr int kMaximumHtmlNesting = 64;
constexpr int kFenceMinimumRun = 3;
constexpr int kIndentSpacesThreshold = 4;
constexpr quint8 kMaskFenced = 1u << 0;
constexpr quint8 kMaskIndented = 1u << 1;
constexpr quint8 kMaskInline = 1u << 2;
constexpr QLatin1StringView kCenterStartMarker("SPANTUI_CENTER_START");
constexpr QLatin1StringView kCenterEndMarker("SPANTUI_CENTER_END");
constexpr QLatin1StringView kCommentOpen("<!--");
constexpr QLatin1StringView kCommentClose("-->");
constexpr QLatin1StringView kImportantAlert("> [!IMPORTANT]");
constexpr QLatin1StringView kImportantReplacement("> **Important**");

struct Tag {
    qsizetype end = -1;
    QStringView name;
    QStringView text;
    bool closing = false;
    bool selfClosing = false;
};

struct BacktickRun {
    qsizetype start = 0;
    qsizetype length = 0;
};

bool isTag(QStringView name, QLatin1StringView expected)
{
    return name.compare(expected, Qt::CaseInsensitive) == 0;
}

bool isHeadingTag(QStringView name)
{
    return name.size() == 2 && (name.at(0) == QLatin1Char('h') || name.at(0) == QLatin1Char('H'))
        && name.at(1) >= QLatin1Char('1') && name.at(1) <= QLatin1Char('6');
}

bool isDiscardedTag(QStringView name)
{
    return isTag(name, QLatin1StringView("script")) || isTag(name, QLatin1StringView("style"))
        || isTag(name, QLatin1StringView("iframe")) || isTag(name, QLatin1StringView("object"))
        || isTag(name, QLatin1StringView("embed"));
}

bool isMasked(const QVector<quint8> &mask, qsizetype pos, bool ignoreIndented)
{
    const quint8 bits = mask.at(pos);
    return ignoreIndented ? ((bits & (kMaskFenced | kMaskInline)) != 0) : (bits != 0);
}

QVector<quint8> codeMask(QStringView source)
{
    QVector<quint8> mask(source.size(), 0);
    qsizetype lineStart = 0;
    QChar fenceCharacter;
    int fenceLength = 0;
    while (lineStart < source.size()) {
        const qsizetype newline = source.indexOf(QLatin1Char('\n'), lineStart);
        const qsizetype lineEnd = newline < 0 ? source.size() : newline;
        qsizetype first = lineStart;
        int spaces = 0;
        while (first < lineEnd && spaces < kIndentSpacesThreshold && source.at(first) == QLatin1Char(' ')) {
            ++first;
            ++spaces;
        }
        int run = 0;
        if (first < lineEnd && (source.at(first) == QLatin1Char('`') || source.at(first) == QLatin1Char('~'))) {
            while (first + run < lineEnd && source.at(first + run) == source.at(first)) ++run;
        }
        const QStringView tail =
            first + run < lineEnd ? source.sliced(first + run, lineEnd - first - run) : QStringView{};
        const bool opensFence = fenceLength == 0 && spaces < kIndentSpacesThreshold && run >= kFenceMinimumRun
            && (source.at(first) != QLatin1Char('`') || !tail.contains(QLatin1Char('`')));
        const bool closesFence = fenceLength > 0 && spaces < kIndentSpacesThreshold && first < lineEnd
            && source.at(first) == fenceCharacter && run >= fenceLength && tail.trimmed().isEmpty();
        const bool indented = fenceLength == 0
            && (spaces >= kIndentSpacesThreshold || (lineStart < lineEnd && source.at(lineStart) == QLatin1Char('\t')));
        const qsizetype fillEnd = newline < 0 ? lineEnd : lineEnd + 1;
        if (fenceLength > 0 || opensFence) {
            std::fill(mask.begin() + lineStart, mask.begin() + fillEnd, kMaskFenced);
        } else if (indented) {
            std::fill(mask.begin() + lineStart, mask.begin() + fillEnd, kMaskIndented);
        }
        if (opensFence) {
            fenceCharacter = source.at(first);
            fenceLength = run;
        } else if (closesFence) {
            fenceCharacter = {};
            fenceLength = 0;
        }
        lineStart = newline < 0 ? source.size() : newline + 1;
    }

    QVector<BacktickRun> runs;
    for (qsizetype position = 0; position < source.size();) {
        if (mask.at(position) != 0 || source.at(position) != QLatin1Char('`')) {
            ++position;
            continue;
        }
        const qsizetype opening = position;
        while (position < source.size() && mask.at(position) == 0 && source.at(position) == QLatin1Char('`')) {
            ++position;
        }
        runs.push_back(BacktickRun{opening, position - opening});
    }
    if (runs.size() < 2) return mask;

    QHash<qsizetype, QVector<qsizetype>> byLength;
    for (qsizetype index = 0; index < runs.size(); ++index) byLength[runs.at(index).length].push_back(index);
    QHash<qsizetype, qsizetype> cursorByLength;
    for (qsizetype index = 0; index < runs.size();) {
        const BacktickRun &open = runs.at(index);
        const QVector<qsizetype> &sameLength = byLength[open.length];
        qsizetype &cursor = cursorByLength[open.length];
        while (cursor < sameLength.size() && sameLength.at(cursor) <= index) ++cursor;
        if (cursor < sameLength.size()) {
            const qsizetype closeIndex = sameLength.at(cursor);
            const BacktickRun &close = runs.at(closeIndex);
            for (qsizetype pos = open.start; pos < close.start + close.length; ++pos) {
                mask[pos] |= kMaskInline;
            }
            ++cursor;
            index = closeIndex + 1;
        } else {
            ++index;
        }
    }
    return mask;
}

Tag readTag(QStringView source, qsizetype start, qsizetype rangeEnd, const QVector<quint8> *mask,
            bool ignoreIndented = false)
{
    Tag tag;
    if (start < 0 || start >= rangeEnd || (mask && isMasked(*mask, start, ignoreIndented))
        || source.at(start) != QLatin1Char('<')) {
        return tag;
    }
    QChar quote;
    const qsizetype limit = std::min(rangeEnd, start + kMaximumTagLength);
    qsizetype end = start + 1;
    for (; end < limit; ++end) {
        if (mask && isMasked(*mask, end, ignoreIndented)) return {};
        const QChar character = source.at(end);
        if (!quote.isNull()) {
            if (character == quote) quote = {};
        } else if (character == QLatin1Char('\'') || character == QLatin1Char('"')) {
            quote = character;
        } else if (character == QLatin1Char('>')) {
            break;
        }
    }
    if (end >= limit || end >= rangeEnd) return {};
    tag.end = end + 1;
    tag.text = source.sliced(start, tag.end - start);
    qsizetype cursor = 1;
    while (cursor < tag.text.size() && tag.text.at(cursor).isSpace()) ++cursor;
    if (cursor < tag.text.size() && tag.text.at(cursor) == QLatin1Char('/')) {
        tag.closing = true;
        ++cursor;
    }
    const qsizetype nameStart = cursor;
    while (cursor < tag.text.size()
           && (tag.text.at(cursor).isLetterOrNumber() || tag.text.at(cursor) == QLatin1Char('-'))) {
        ++cursor;
    }
    tag.name = tag.text.sliced(nameStart, cursor - nameStart);
    tag.selfClosing = tag.text.first(tag.text.size() - 1).trimmed().endsWith(QLatin1Char('/'));
    if (tag.name.isEmpty()) return {};
    return tag;
}

QString attribute(QStringView tag, QLatin1StringView name)
{
    if (tag.isEmpty()) return {};
    qsizetype pos = 0;
    if (tag.at(pos) == QLatin1Char('<')) {
        ++pos;
        while (pos < tag.size() && tag.at(pos).isSpace()) ++pos;
        if (pos < tag.size() && tag.at(pos) == QLatin1Char('/')) ++pos;
        while (pos < tag.size() && (tag.at(pos).isLetterOrNumber() || tag.at(pos) == QLatin1Char('-'))) ++pos;
    }
    while (pos < tag.size()) {
        while (pos < tag.size() && tag.at(pos).isSpace()) ++pos;
        if (pos >= tag.size() || tag.at(pos) == QLatin1Char('>')) break;
        if (tag.at(pos) == QLatin1Char('/')) {
            ++pos;
            continue;
        }
        const qsizetype nameStart = pos;
        while (pos < tag.size() && !tag.at(pos).isSpace() && tag.at(pos) != QLatin1Char('=')
               && tag.at(pos) != QLatin1Char('>') && tag.at(pos) != QLatin1Char('/')) {
            ++pos;
        }
        const QStringView attrName = tag.sliced(nameStart, pos - nameStart);
        if (attrName.isEmpty()) {
            ++pos;
            continue;
        }
        while (pos < tag.size() && tag.at(pos).isSpace()) ++pos;
        if (pos >= tag.size() || tag.at(pos) != QLatin1Char('=')) continue;
        ++pos;
        while (pos < tag.size() && tag.at(pos).isSpace()) ++pos;
        if (pos >= tag.size() || tag.at(pos) == QLatin1Char('>')) break;
        QStringView value;
        if (tag.at(pos) == QLatin1Char('"') || tag.at(pos) == QLatin1Char('\'')) {
            const QChar quote = tag.at(pos++);
            const qsizetype valueStart = pos;
            while (pos < tag.size() && tag.at(pos) != quote) ++pos;
            value = tag.sliced(valueStart, pos - valueStart);
            if (pos < tag.size()) ++pos;
            if (attrName.compare(name, Qt::CaseInsensitive) == 0) return value.toString();
        } else {
            const qsizetype valueStart = pos;
            while (pos < tag.size() && !tag.at(pos).isSpace() && tag.at(pos) != QLatin1Char('>')) ++pos;
            value = tag.sliced(valueStart, pos - valueStart);
            if (!value.isEmpty() && attrName.compare(name, Qt::CaseInsensitive) == 0) return value.toString();
        }
    }
    return {};
}

qsizetype closingTag(QStringView source, const QVector<quint8> &mask, qsizetype from, qsizetype rangeEnd,
                     QStringView name, Tag *closing)
{
    int depth = 1;
    const qsizetype limit = std::min(rangeEnd, from + kMaximumHtmlFragmentLength);
    qsizetype cursor = from;
    while (cursor < limit) {
        cursor = source.indexOf(QLatin1Char('<'), cursor);
        if (cursor < 0 || cursor >= limit) break;
        if (source.sliced(cursor, limit - cursor).startsWith(kCommentOpen)) {
            const qsizetype commentEnd = source.indexOf(kCommentClose, cursor + kCommentOpen.size());
            if (commentEnd < 0 || commentEnd >= limit) return -1;
            cursor = commentEnd + kCommentClose.size();
            continue;
        }
        const Tag candidate = readTag(source, cursor, rangeEnd, &mask, true);
        if (candidate.end < 0) {
            ++cursor;
            continue;
        }
        if (candidate.name.compare(name, Qt::CaseInsensitive) == 0) {
            if (candidate.closing)
                --depth;
            else if (!candidate.selfClosing && ++depth > kMaximumHtmlNesting)
                return -1;
            if (depth == 0) {
                *closing = candidate;
                return cursor;
            }
        }
        cursor = candidate.end;
    }
    return -1;
}

bool hasUnsafeUrlChar(QStringView text)
{
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (u < 0x20u || u == 0x7Fu || ch == QLatin1Char('<') || ch == QLatin1Char('>') || ch == QLatin1Char('\\')) {
            return true;
        }
    }
    return false;
}

std::optional<char32_t> decodeHtmlEntity(QStringView entity)
{
    if (entity.isEmpty()) return std::nullopt;
    if (entity.at(0) == QLatin1Char('#')) {
        if (entity.size() < 2) return std::nullopt;
        const bool hex = entity.at(1) == QLatin1Char('x') || entity.at(1) == QLatin1Char('X');
        const QStringView digits = entity.sliced(hex ? 2 : 1);
        if (digits.isEmpty()) return std::nullopt;
        char32_t value = 0;
        const char32_t base = hex ? 16u : 10u;
        for (const QChar ch : digits) {
            int digit = -1;
            const ushort u = ch.unicode();
            if (u >= '0' && u <= '9') {
                digit = u - '0';
            } else if (hex && u >= 'a' && u <= 'f') {
                digit = 10 + (u - 'a');
            } else if (hex && u >= 'A' && u <= 'F') {
                digit = 10 + (u - 'A');
            } else {
                return std::nullopt;
            }
            if (value <= 0x10FFFFu) {
                value = value * base + char32_t(digit);
            }
        }
        if (value > 0x10FFFFu || (value >= 0xD800u && value <= 0xDFFFu)) {
            return char32_t(0xFFFDu);
        }
        return value;
    }
    if (entity.compare(QLatin1StringView("tab"), Qt::CaseInsensitive) == 0) return char32_t('\t');
    if (entity.compare(QLatin1StringView("newline"), Qt::CaseInsensitive) == 0) return char32_t('\n');
    struct NamedAsciiEntity {
        QLatin1StringView name;
        char ch;
    };
    static constexpr NamedAsciiEntity kEntities[] = {
        {QLatin1StringView("AMP"), '&'},      {QLatin1StringView("DiacriticalGrave"), '`'},
        {QLatin1StringView("GT"), '>'},       {QLatin1StringView("Hat"), '^'},
        {QLatin1StringView("LT"), '<'},       {QLatin1StringView("QUOT"), '"'},
        {QLatin1StringView("UnderBar"), '_'}, {QLatin1StringView("VerticalLine"), '|'},
        {QLatin1StringView("amp"), '&'},      {QLatin1StringView("apos"), '\''},
        {QLatin1StringView("ast"), '*'},      {QLatin1StringView("bsol"), '\\'},
        {QLatin1StringView("colon"), ':'},    {QLatin1StringView("comma"), ','},
        {QLatin1StringView("commat"), '@'},   {QLatin1StringView("dollar"), '$'},
        {QLatin1StringView("equals"), '='},   {QLatin1StringView("excl"), '!'},
        {QLatin1StringView("grave"), '`'},    {QLatin1StringView("gt"), '>'},
        {QLatin1StringView("lbrace"), '{'},   {QLatin1StringView("lbrack"), '['},
        {QLatin1StringView("lcub"), '{'},     {QLatin1StringView("lowbar"), '_'},
        {QLatin1StringView("lpar"), '('},     {QLatin1StringView("lsqb"), '['},
        {QLatin1StringView("lt"), '<'},       {QLatin1StringView("midast"), '*'},
        {QLatin1StringView("num"), '#'},      {QLatin1StringView("percnt"), '%'},
        {QLatin1StringView("period"), '.'},   {QLatin1StringView("plus"), '+'},
        {QLatin1StringView("quest"), '?'},    {QLatin1StringView("quot"), '"'},
        {QLatin1StringView("rbrace"), '}'},   {QLatin1StringView("rbrack"), ']'},
        {QLatin1StringView("rcub"), '}'},     {QLatin1StringView("rpar"), ')'},
        {QLatin1StringView("rsqb"), ']'},     {QLatin1StringView("semi"), ';'},
        {QLatin1StringView("sol"), '/'},      {QLatin1StringView("verbar"), '|'},
        {QLatin1StringView("vert"), '|'},
    };
    for (const NamedAsciiEntity &entry : kEntities) {
        if (entity == entry.name) return char32_t(entry.ch);
    }
    return std::nullopt;
}

QString decodeHtmlEntities(QStringView raw)
{
    if (!raw.contains(QLatin1Char('&'))) return raw.toString();
    QString out;
    out.reserve(raw.size());
    for (qsizetype i = 0; i < raw.size();) {
        if (raw.at(i) == QLatin1Char('&')) {
            qsizetype end = i + 1;
            if (end < raw.size() && raw.at(end) == QLatin1Char('#')) ++end;
            while (end < raw.size() && raw.at(end).isLetterOrNumber()) ++end;
            if (end < raw.size() && raw.at(end) == QLatin1Char(';') && end > i + 1) {
                if (const auto cp = decodeHtmlEntity(raw.sliced(i + 1, end - i - 1))) {
                    if (*cp <= 0xFFFFu) {
                        out.append(QChar(ushort(*cp)));
                    } else {
                        out.append(QChar(QChar::highSurrogate(*cp)));
                        out.append(QChar(QChar::lowSurrogate(*cp)));
                    }
                    i = end + 1;
                    continue;
                }
            }
        }
        out.append(raw.at(i++));
    }
    return out;
}

bool isSafeUrl(const QString &url, bool isImage)
{
    if (url.isEmpty() || hasUnsafeUrlChar(url)) return false;
    const QString canonical = decodeHtmlEntities(url);
    if (hasUnsafeUrlChar(canonical)) return false;
    const QString trimmed = canonical.trimmed();
    if (trimmed.isEmpty()) return false;
    qsizetype colon = -1;
    for (qsizetype i = 0; i < trimmed.size(); ++i) {
        const QChar ch = trimmed.at(i);
        if (ch == QLatin1Char(':')) {
            colon = i;
            break;
        }
        if (ch == QLatin1Char('/') || ch == QLatin1Char('?') || ch == QLatin1Char('#')) break;
    }
    if (colon < 0) return !trimmed.startsWith(QLatin1StringView("//"));
    const QStringView scheme = QStringView(trimmed).left(colon);
    if (scheme.compare(QLatin1StringView("https"), Qt::CaseInsensitive) == 0
        || scheme.compare(QLatin1StringView("http"), Qt::CaseInsensitive) == 0) {
        return true;
    }
    return !isImage && scheme.compare(QLatin1StringView("mailto"), Qt::CaseInsensitive) == 0;
}

qreal parseHtmlWidth(const QString &raw)
{
    QString trimmed = raw.trimmed();
    if (trimmed.endsWith(QLatin1StringView("px"), Qt::CaseInsensitive)) {
        trimmed.chop(2);
        trimmed = trimmed.trimmed();
    }
    bool ok = false;
    const qreal value = trimmed.toDouble(&ok);
    return (ok && std::isfinite(value) && value > 0.0) ? value : 0.0;
}

QString escapedLabel(QString value)
{
    value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    value.replace(QLatin1Char(']'), QStringLiteral("\\]"));
    return value;
}

QString imageMarkdown(QStringView tag, QHash<QString, qreal> *widths)
{
    const QString source = attribute(tag, QLatin1StringView("src")).trimmed();
    if (!isSafeUrl(source, true)) return {};
    const qreal width = parseHtmlWidth(attribute(tag, QLatin1StringView("width")));
    if (width > 0) widths->insert(source, width);
    return QStringLiteral("![%1](<%2>)").arg(escapedLabel(attribute(tag, QLatin1StringView("alt"))), source);
}

void appendBlock(QString *markdown, const QString &replacement)
{
    if (!markdown->isEmpty() && !markdown->endsWith(QLatin1Char('\n'))) markdown->append(QLatin1Char('\n'));
    if (!markdown->isEmpty() && !markdown->endsWith(QStringLiteral("\n\n"))) markdown->append(QLatin1Char('\n'));
    markdown->append(replacement.trimmed());
    if (!markdown->endsWith(QStringLiteral("\n\n"))) markdown->append(QStringLiteral("\n\n"));
}

int maxBacktickRun(QStringView text)
{
    int longest = 0;
    int current = 0;
    for (const QChar ch : text) {
        if (ch == QLatin1Char('`')) {
            ++current;
            if (current > longest) longest = current;
        } else {
            current = 0;
        }
    }
    return longest;
}

QString replaceImportantAlerts(const QString &markdown)
{
    if (!markdown.contains(kImportantAlert, Qt::CaseInsensitive)) return markdown;
    const QStringView view(markdown);
    const QVector<quint8> mask = codeMask(view);
    QString out;
    qsizetype copied = 0;
    qsizetype pos = 0;
    while ((pos = view.indexOf(kImportantAlert, pos, Qt::CaseInsensitive)) >= 0) {
        if (mask.at(pos) == 0) {
            if (out.isEmpty()) out.reserve(markdown.size());
            out.append(view.sliced(copied, pos - copied));
            out.append(kImportantReplacement);
            pos += kImportantAlert.size();
            copied = pos;
        } else {
            pos += kImportantAlert.size();
        }
    }
    if (out.isEmpty()) return markdown;
    out.append(view.sliced(copied));
    return out;
}

QString adaptFragment(QStringView source, const QVector<quint8> &mask, qsizetype start, qsizetype end, bool dark,
                      QHash<QString, qreal> *imageWidths, bool *hasCenterMarkers, bool ignoreIndented = false,
                      bool stripHtmlIndent = false)
{
    QString markdown;
    markdown.reserve(end - start);
    qsizetype cursor = start;
    while (cursor < end) {
        if (stripHtmlIndent && (cursor == start || source.at(cursor - 1) == QLatin1Char('\n'))
            && !isMasked(mask, cursor, true) && (mask.at(cursor) & kMaskIndented) != 0) {
            while (cursor < end && (source.at(cursor) == QLatin1Char(' ') || source.at(cursor) == QLatin1Char('\t'))) {
                ++cursor;
            }
            if (cursor >= end) break;
        }
        if (isMasked(mask, cursor, ignoreIndented) || source.at(cursor) != QLatin1Char('<')) {
            const qsizetype plainStart = cursor++;
            while (cursor < end && (isMasked(mask, cursor, ignoreIndented) || source.at(cursor) != QLatin1Char('<'))) {
                if (stripHtmlIndent && source.at(cursor - 1) == QLatin1Char('\n') && !isMasked(mask, cursor, true)
                    && (mask.at(cursor) & kMaskIndented) != 0) {
                    break;
                }
                ++cursor;
            }
            markdown.append(source.sliced(plainStart, cursor - plainStart));
            continue;
        }
        if (source.sliced(cursor, end - cursor).startsWith(kCommentOpen)) {
            const qsizetype commentEnd = source.indexOf(kCommentClose, cursor + kCommentOpen.size());
            const qsizetype stop =
                (commentEnd < 0 || commentEnd + kCommentClose.size() > end) ? end : commentEnd + kCommentClose.size();
            markdown.append(source.sliced(cursor, stop - cursor));
            cursor = stop;
            continue;
        }
        const Tag tag = readTag(source, cursor, end, &mask, ignoreIndented);
        if (tag.end < 0) {
            markdown.append(source.at(cursor++));
            continue;
        }
        if (tag.closing) {
            if (isDiscardedTag(tag.name)) {
                cursor = tag.end;
            } else {
                markdown.append(source.at(cursor++));
            }
            continue;
        }
        if (isTag(tag.name, QLatin1StringView("pre"))) {
            Tag close;
            const qsizetype closeStart = closingTag(source, mask, tag.end, end, tag.name, &close);
            if (closeStart >= 0) {
                markdown.append(source.sliced(cursor, close.end - cursor));
                cursor = close.end;
                continue;
            }
        }
        if (isDiscardedTag(tag.name)) {
            if (isTag(tag.name, QLatin1StringView("embed")) || tag.selfClosing) {
                cursor = tag.end;
                continue;
            }
            Tag close;
            const qsizetype closeStart = closingTag(source, mask, tag.end, end, tag.name, &close);
            cursor = closeStart >= 0 ? close.end : tag.end;
            continue;
        }
        if (isTag(tag.name, QLatin1StringView("img"))) {
            markdown.append(imageMarkdown(tag.text, imageWidths));
            cursor = tag.end;
            continue;
        }
        if (isTag(tag.name, QLatin1StringView("br"))) {
            markdown.append(QLatin1Char('\n'));
            cursor = tag.end;
            continue;
        }
        if (isTag(tag.name, QLatin1StringView("picture"))) {
            Tag close;
            const qsizetype closeStart = closingTag(source, mask, tag.end, end, tag.name, &close);
            if (closeStart >= 0) {
                QString selected;
                QStringView fallback;
                qsizetype item = tag.end;
                while (item < closeStart) {
                    item = source.indexOf(QLatin1Char('<'), item);
                    if (item < 0 || item >= closeStart) break;
                    const Tag child = readTag(source, item, closeStart, nullptr);
                    if (child.end < 0) {
                        ++item;
                        continue;
                    }
                    if (isTag(child.name, QLatin1StringView("source"))) {
                        const QString media = attribute(child.text, QLatin1StringView("media"));
                        const bool matches = dark ? media.contains(QLatin1StringView("dark"), Qt::CaseInsensitive)
                                                  : media.contains(QLatin1StringView("light"), Qt::CaseInsensitive);
                        if (matches) {
                            const QString candidate = attribute(child.text, QLatin1StringView("srcset"))
                                                          .section(QLatin1Char(','), 0, 0)
                                                          .trimmed()
                                                          .section(QLatin1Char(' '), 0, 0)
                                                          .trimmed();
                            if (isSafeUrl(candidate, true)) selected = candidate;
                        }
                    } else if (isTag(child.name, QLatin1StringView("img"))) {
                        fallback = child.text;
                    }
                    item = child.end;
                }
                if (!selected.isEmpty()) {
                    const qreal width = parseHtmlWidth(attribute(fallback, QLatin1StringView("width")));
                    if (width > 0) imageWidths->insert(selected, width);
                    markdown.append(QStringLiteral("![%1](<%2>)")
                                        .arg(escapedLabel(attribute(fallback, QLatin1StringView("alt"))), selected));
                } else {
                    markdown.append(imageMarkdown(fallback, imageWidths));
                }
                cursor = close.end;
                continue;
            }
        }
        const bool isDiv = isTag(tag.name, QLatin1StringView("div"));
        const bool isHeading = isHeadingTag(tag.name);
        const bool isAnchor = isTag(tag.name, QLatin1StringView("a"));
        const bool isCode = isTag(tag.name, QLatin1StringView("code"));
        if (isDiv || isHeading || isAnchor || isCode) {
            Tag close;
            const qsizetype closeStart = closingTag(source, mask, tag.end, end, tag.name, &close);
            if (closeStart >= 0) {
                QString replacement = adaptFragment(source, mask, tag.end, closeStart, dark, imageWidths,
                                                    hasCenterMarkers, true, !isCode);
                if (isHeading) {
                    const QString prefix = QString(tag.name.at(1).digitValue(), QLatin1Char('#')) + QLatin1Char(' ');
                    replacement = replacement.trimmed();
                    const qsizetype lastNewline = replacement.lastIndexOf(QLatin1Char('\n'));
                    if (lastNewline >= 0) {
                        replacement = replacement.left(lastNewline) + QLatin1Char('\n') + prefix
                            + replacement.mid(lastNewline + 1).trimmed();
                    } else {
                        replacement = prefix + replacement;
                    }
                } else if (isAnchor) {
                    if (replacement.contains(QLatin1Char('\n'))) replacement = replacement.trimmed();
                    const QString href = attribute(tag.text, QLatin1StringView("href")).trimmed();
                    if (isSafeUrl(href, false)) replacement = QStringLiteral("[%1](<%2>)").arg(replacement, href);
                } else if (isCode) {
                    const QString delimiter(maxBacktickRun(replacement) + 1, QLatin1Char('`'));
                    const bool allSpaces = !replacement.isEmpty()
                        && std::all_of(replacement.cbegin(), replacement.cend(),
                                       [](QChar ch) { return ch == QLatin1Char(' '); });
                    const bool needsPad = !replacement.isEmpty() && !allSpaces
                        && (replacement.front() == QLatin1Char('`') || replacement.back() == QLatin1Char('`')
                            || replacement.front() == QLatin1Char(' ') || replacement.back() == QLatin1Char(' '));
                    if (needsPad) {
                        replacement = delimiter + QLatin1Char(' ') + replacement + QLatin1Char(' ') + delimiter;
                    } else {
                        replacement = delimiter + replacement + delimiter;
                    }
                } else if (isDiv
                           && attribute(tag.text, QLatin1StringView("align"))
                                   .compare(QLatin1StringView("center"), Qt::CaseInsensitive)
                               == 0) {
                    *hasCenterMarkers = true;
                    replacement = QStringLiteral("%1\n\n%2\n\n%3")
                                      .arg(kCenterStartMarker, replacement.trimmed(), kCenterEndMarker);
                }
                if (isDiv || isHeading)
                    appendBlock(&markdown, replacement);
                else
                    markdown.append(replacement);
                cursor = close.end;
                continue;
            }
        }
        markdown.append(tag.text);
        cursor = tag.end;
    }
    return markdown;
}
} // namespace

MarkdownGfmAdapter::Result MarkdownGfmAdapter::adapt(const QString &source, bool dark)
{
    Result result;
    bool hasCenterMarkers = false;
    if (!source.contains(QLatin1Char('<'))) {
        result.markdown = source;
    } else {
        const QStringView view(source);
        const QVector<quint8> mask = codeMask(view);
        result.markdown = adaptFragment(view, mask, 0, view.size(), dark, &result.imageWidths, &hasCenterMarkers);
    }
    if (hasCenterMarkers) {
        QTextDocument markedDocument;
        markedDocument.setMarkdown(result.markdown,
                                   static_cast<QTextDocument::MarkdownFeatures>(QTextDocument::MarkdownDialectGitHub
                                                                                | QTextDocument::MarkdownNoHTML));
        int centerDepth = 0;
        int cleanBlockIndex = 0;
        for (QTextBlock block = markedDocument.begin(); block.isValid(); block = block.next()) {
            const QString text = block.text().trimmed();
            if (text == kCenterStartMarker) {
                ++centerDepth;
                continue;
            }
            if (text == kCenterEndMarker) {
                centerDepth = std::max(0, centerDepth - 1);
                continue;
            }
            if (centerDepth > 0) result.centeredBlocks.insert(cleanBlockIndex);
            ++cleanBlockIndex;
        }
        const QString startMarker(kCenterStartMarker);
        const QString endMarker(kCenterEndMarker);
        result.markdown.replace(startMarker + QStringLiteral("\n\n"), QString{});
        result.markdown.replace(QStringLiteral("\n\n") + endMarker, QString{});
        result.markdown.replace(startMarker, QString{});
        result.markdown.replace(endMarker, QString{});
    }
    while (!result.markdown.isEmpty()
           && (result.markdown.back() == QLatin1Char('\n') || result.markdown.back() == QLatin1Char('\r'))) {
        result.markdown.chop(1);
    }
    result.markdown = replaceImportantAlerts(result.markdown);
    return result;
}
