#include "documents/code_viewport_item.h"

#include "graphics/glyph_atlas.h"
#include "graphics/glyph_run_cache.h"
#include "graphics/unicode_text.h"

#include <QClipboard>
#include <QCursor>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QHoverEvent>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QRawFont>
#include <QStyleHints>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>

namespace {

using span::graphics::GlyphAtlas;
using span::graphics::GlyphBatch;
using span::graphics::GlyphInk;
using span::graphics::GlyphMetrics;
using span::graphics::GlyphRunCache;
using span::graphics::GlyphVertex;

constexpr int kMaxLayoutCacheEntries = 512;
constexpr int kMaxPreparedRowEntries = 512;
constexpr int kGutterDigitCount = 10;
constexpr int kMaxIntDigits = 12;
constexpr int kLongLineThreshold = 2048;
constexpr int kLongLineWindowMarginChars = 128;
constexpr int kLongLineBucketCols = 128;
constexpr qreal kLongLineRefetchMarginFactor = 0.25;
constexpr int kMaxEnsureCursorScrollPasses = 3;
constexpr int kMaxAtlasRolloverRetries = 6;
constexpr ushort kAsciiPrintableMin = 0x20;
constexpr ushort kAsciiPrintableMax = 0x7E;
constexpr qsizetype kQuadVertexCount = 4;
constexpr qsizetype kQuadIndexCount = 6;
constexpr qsizetype kBatchShrinkThreshold = 65536;
constexpr qsizetype kBatchKeepSmallThreshold = 4096;
constexpr qsizetype kVertsPerCodeRowEstimate = 160;
constexpr qsizetype kIndicesPerCodeRowEstimate = 240;
constexpr qsizetype kVertsPerGutterRowEstimate = 32;
constexpr qsizetype kIndicesPerGutterRowEstimate = 48;
constexpr int kCursorBlinkIntervalMs = 530;
constexpr qint64 kCursorBlinkHoldMs = 10000;
constexpr int kAutoScrollIntervalMs = 36;
constexpr int kMultiClickThresholdMs = 420;
constexpr qreal kDragArmDistancePx = 4.0;
constexpr qreal kGitStripeWidth = 3.0;
constexpr qreal kGitStripeEndInset = 2.0;
constexpr qreal kEditorTopPadding = 6.0;
constexpr qreal kEditorBottomPadding = 14.0;
constexpr qreal kDiffTopPadding = 4.0;
constexpr qreal kDiffBottomPadding = 4.0;
constexpr qreal kCodeLeftPadding = 14.0;
constexpr qreal kCodeRightPadding = 24.0;
constexpr qreal kGutterShadowWidth = 8.0;
constexpr qreal kEditorGutterLeadingPad = 12.0;
constexpr qreal kEditorGutterTrailingPad = 10.0;
constexpr int kEditorGutterMinDigits = 2;
constexpr qreal kCaretWidth = 2.0;
constexpr int kIndentLookaroundLines = 16;

struct LongLineSlice {
    int startChar = 0;
    int endChar = 0;
    qreal originX = 0.0;
};

bool isBlankLine(QStringView text) noexcept
{
    for (const QChar ch : text) {
        if (!ch.isSpace()) {
            return false;
        }
    }
    return true;
}

void resetBatch(GlyphBatch &batch, qsizetype minVerts, qsizetype minIndices)
{
    if (batch.vertices.capacity() > kBatchShrinkThreshold && minVerts < kBatchKeepSmallThreshold) {
        batch.clear();
    } else {
        batch.vertices.resize(0);
        batch.indices.resize(0);
    }
    if (batch.vertices.capacity() < minVerts) {
        batch.vertices.reserve(minVerts);
    }
    if (batch.indices.capacity() < minIndices) {
        batch.indices.reserve(minIndices);
    }
}

template <typename Map, typename TickFn> void evictOldestHalf(Map &cache, TickFn tickOf)
{
    const qsizetype count = cache.size();
    if (count <= 1) {
        return;
    }
    QVector<QPair<quint64, quint64>> order;
    order.reserve(count);
    for (auto it = cache.cbegin(); it != cache.cend(); ++it) {
        order.push_back({tickOf(it.value()), it.key()});
    }
    const qsizetype evictCount = count / 2;
    std::nth_element(
        order.begin(), order.begin() + evictCount, order.end(),
        [](const QPair<quint64, quint64> &a, const QPair<quint64, quint64> &b) { return a.first < b.first; });
    for (qsizetype i = 0; i < evictCount; ++i) {
        cache.remove(order.at(i).second);
    }
}

qreal visualXForChar(const QString &line, int charIndex, int tab, qreal spaceAdvance)
{
    const int limit = std::clamp(charIndex, 0, int(line.size()));
    const QChar *data = line.constData();
    int col = 0;
    int i = 0;
    while (i < limit) {
        const ushort u = data[i].unicode();
        if (u >= kAsciiPrintableMin && u <= kAsciiPrintableMax) {
            ++col;
            ++i;
            continue;
        }
        if (u == '\t') {
            col += tab - (col % tab);
            ++i;
            continue;
        }
        char32_t cp = u;
        int step = 1;
        if (QChar::isHighSurrogate(u) && i + 1 < limit && QChar::isLowSurrogate(data[i + 1].unicode())) {
            cp = QChar::surrogateToUcs4(u, data[i + 1].unicode());
            step = 2;
        }
        col += span::graphics::unicode::codepointWidth(cp);
        i += step;
    }
    return col * spaceAdvance;
}

LongLineSlice computeLongLineSlice(const QString &line, qreal viewLeftX, qreal viewRightX, int tab, qreal spaceAdvance)
{
    const int len = int(line.size());
    if (len <= kLongLineThreshold) {
        return {0, len, 0.0};
    }
    const int safeTab = std::max(1, tab);
    const int bucket = std::max(safeTab, (kLongLineBucketCols / safeTab) * safeTab);
    const qreal safeAdvance = std::max<qreal>(1.0, spaceAdvance);
    const qreal marginPx = kLongLineWindowMarginChars * safeAdvance;
    const int rawStartCol = std::max(0, int(std::floor((viewLeftX - marginPx) / safeAdvance)));
    const int targetStartCol = (rawStartCol / bucket) * bucket;
    const int rawEndCol = std::max(targetStartCol + bucket * 2, int(std::ceil((viewRightX + marginPx) / safeAdvance)));
    const int targetEndCol = ((rawEndCol + bucket - 1) / bucket) * bucket;

    const QChar *data = line.constData();
    int col = 0;
    int startChar = 0;
    int startCol = 0;
    int lastAlignedChar = 0;
    int lastAlignedCol = 0;
    bool foundStart = (targetStartCol == 0);
    int endChar = len;
    int i = 0;
    while (i < len) {
        const ushort u = data[i].unicode();
        int step = 1;
        int w = 1;
        if (u >= kAsciiPrintableMin && u <= kAsciiPrintableMax) {
            w = 1;
        } else if (u == '\t') {
            w = safeTab - (col % safeTab);
        } else {
            char32_t cp = u;
            if (QChar::isHighSurrogate(u) && i + 1 < len && QChar::isLowSurrogate(data[i + 1].unicode())) {
                cp = QChar::surrogateToUcs4(u, data[i + 1].unicode());
                step = 2;
            }
            w = span::graphics::unicode::codepointWidth(cp);
        }
        if (!foundStart && w > 0) {
            if ((col % safeTab) == 0) {
                lastAlignedChar = i;
                lastAlignedCol = col;
            }
            if (col >= targetStartCol) {
                if ((col % safeTab) == 0) {
                    startChar = i;
                    startCol = col;
                } else if (col - lastAlignedCol <= kLongLineWindowMarginChars) {
                    startChar = lastAlignedChar;
                    startCol = lastAlignedCol;
                } else {
                    startChar = i;
                    startCol = col;
                }
                foundStart = true;
            }
        }
        if (foundStart && col >= targetEndCol && w > 0) {
            endChar = i;
            break;
        }
        col += w;
        i += step;
    }
    if (!foundStart) {
        startChar = len;
        startCol = col;
        endChar = len;
    }
    return {startChar, endChar, startCol * safeAdvance};
}

bool nearlyEqual(qreal left, qreal right)
{
    return std::abs(left - right) <= 0.0001;
}

int digitCount(int value)
{
    int digits = 1;
    int n = std::max(1, value);
    while (n >= 10) {
        n /= 10;
        ++digits;
    }
    return digits;
}

qreal snapToPixel(qreal value, qreal dpr)
{
    return std::round(value * dpr) / dpr;
}

QColor withAlpha(QColor color, qreal alpha)
{
    color.setAlphaF(std::clamp(alpha, 0.0, 1.0));
    return color;
}

bool isDarkSurface(const QColor &color)
{
    return (0.2126 * color.redF() + 0.7152 * color.greenF() + 0.0722 * color.blueF()) < 0.5;
}

void emitQuadIndices(QVector<quint32> &indices, quint32 first)
{
    indices.push_back(first);
    indices.push_back(first + 1);
    indices.push_back(first + 2);
    indices.push_back(first + 2);
    indices.push_back(first + 1);
    indices.push_back(first + 3);
}

QPointF solidUv(const GlyphAtlas &atlas)
{
    return GlyphAtlas::solidTexel() / qreal(atlas.size(GlyphAtlas::Page::Mask));
}

void appendSolidRect(GlyphBatch &batch, const QRectF &rect, const QColor &color, const GlyphAtlas &atlas)
{
    if (rect.isEmpty() || !color.isValid() || color.alpha() == 0) return;
    const GlyphInk ink = span::graphics::premultiplyColor(color);
    const QPointF uv = solidUv(atlas);
    const float u = float(uv.x());
    const float v = float(uv.y());
    const quint32 first = quint32(batch.vertices.size());
    batch.vertices.push_back({float(rect.left()), float(rect.top()), u, v, ink.r, ink.g, ink.b, ink.a, 0, 0, 0, 0});
    batch.vertices.push_back({float(rect.right()), float(rect.top()), u, v, ink.r, ink.g, ink.b, ink.a, 0, 0, 0, 0});
    batch.vertices.push_back({float(rect.left()), float(rect.bottom()), u, v, ink.r, ink.g, ink.b, ink.a, 0, 0, 0, 0});
    batch.vertices.push_back({float(rect.right()), float(rect.bottom()), u, v, ink.r, ink.g, ink.b, ink.a, 0, 0, 0, 0});
    emitQuadIndices(batch.indices, first);
}

void appendRoundedRect(GlyphBatch &batch, const QRectF &rect, qreal radius, const QColor &color,
                       const GlyphAtlas &atlas)
{
    if (rect.isEmpty() || !color.isValid() || color.alpha() == 0) return;
    const qreal r = std::min({radius, rect.width() * 0.5, rect.height() * 0.5});
    if (r <= 0.25) {
        appendSolidRect(batch, rect, color, atlas);
        return;
    }
    const GlyphInk ink = span::graphics::premultiplyColor(color);
    const QPointF uv = solidUv(atlas);
    const float u = float(uv.x());
    const float v = float(uv.y());
    constexpr qreal kDiag = 0.2928932188;
    const qreal c = r * kDiag;
    const qreal l = rect.left();
    const qreal t = rect.top();
    const qreal ri = rect.right();
    const qreal b = rect.bottom();
    const QPointF pts[12] = {
        {l + r, t},  {ri - r, t}, {ri - c, t + c}, {ri, t + r}, {ri, b - r}, {ri - c, b - c},
        {ri - r, b}, {l + r, b},  {l + c, b - c},  {l, b - r},  {l, t + r},  {l + c, t + c},
    };
    const quint32 first = quint32(batch.vertices.size());
    for (const QPointF &p : pts) {
        batch.vertices.push_back({float(p.x()), float(p.y()), u, v, ink.r, ink.g, ink.b, ink.a, 0, 0, 0, 0});
    }
    for (quint32 i = 1; i + 1 < 12; ++i) {
        batch.indices.push_back(first);
        batch.indices.push_back(first + i);
        batch.indices.push_back(first + i + 1);
    }
}

void appendHorizontalGradient(GlyphBatch &batch, const QRectF &rect, const QColor &leftColor, const QColor &rightColor,
                              const GlyphAtlas &atlas)
{
    if (rect.isEmpty()) return;
    const GlyphInk leftInk = span::graphics::premultiplyColor(leftColor);
    const GlyphInk rightInk = span::graphics::premultiplyColor(rightColor);
    const QPointF uv = solidUv(atlas);
    const float u = float(uv.x());
    const float v = float(uv.y());
    const quint32 first = quint32(batch.vertices.size());
    batch.vertices.push_back(
        {float(rect.left()), float(rect.top()), u, v, leftInk.r, leftInk.g, leftInk.b, leftInk.a, 0, 0, 0, 0});
    batch.vertices.push_back(
        {float(rect.right()), float(rect.top()), u, v, rightInk.r, rightInk.g, rightInk.b, rightInk.a, 0, 0, 0, 0});
    batch.vertices.push_back(
        {float(rect.left()), float(rect.bottom()), u, v, leftInk.r, leftInk.g, leftInk.b, leftInk.a, 0, 0, 0, 0});
    batch.vertices.push_back(
        {float(rect.right()), float(rect.bottom()), u, v, rightInk.r, rightInk.g, rightInk.b, rightInk.a, 0, 0, 0, 0});
    emitQuadIndices(batch.indices, first);
}

void appendTriangle(GlyphBatch &batch, const QPointF &p0, const QPointF &p1, const QPointF &p2, const QColor &color,
                    const GlyphAtlas &atlas)
{
    if (!color.isValid() || color.alpha() == 0) return;
    const GlyphInk ink = span::graphics::premultiplyColor(color);
    const QPointF uv = solidUv(atlas);
    const float u = float(uv.x());
    const float v = float(uv.y());
    const quint32 first = quint32(batch.vertices.size());
    batch.vertices.push_back({float(p0.x()), float(p0.y()), u, v, ink.r, ink.g, ink.b, ink.a, 0, 0, 0, 0});
    batch.vertices.push_back({float(p1.x()), float(p1.y()), u, v, ink.r, ink.g, ink.b, ink.a, 0, 0, 0, 0});
    batch.vertices.push_back({float(p2.x()), float(p2.y()), u, v, ink.r, ink.g, ink.b, ink.a, 0, 0, 0, 0});
    batch.indices.push_back(first);
    batch.indices.push_back(first + 1);
    batch.indices.push_back(first + 2);
}

void appendTextLayout(GlyphBatch &batch, const QTextLayout &layout, const QPointF &origin, const QColor &color,
                      GlyphRunCache &cache)
{
    if (!color.isValid() || color.alpha() == 0) return;
    const GlyphInk textInk = span::graphics::premultiplyColor(color);
    const GlyphInk colorInk{uchar(color.alpha()), uchar(color.alpha()), uchar(color.alpha()), uchar(color.alpha())};
    for (const QGlyphRun &run : layout.glyphRuns()) {
        const QRawFont raw = run.rawFont();
        const int fontId = cache.fontIndex(raw);
        const QList<quint32> indexes = run.glyphIndexes();
        const QList<QPointF> positions = run.positions();
        for (qsizetype i = 0; i < indexes.size(); ++i) {
            const GlyphMetrics &glyph = cache.glyph(fontId, raw, indexes.at(i));
            if (glyph.texels.isNull()) continue;
            const GlyphAtlas &atlas = *cache.atlas();
            const qreal scale = 1.0 / atlas.size(glyph.color ? GlyphAtlas::Page::Color : GlyphAtlas::Page::Mask);
            const QRectF quad = glyph.quad.translated(origin + positions.at(i));
            const float left = float(glyph.texels.left() * scale);
            const float top = float(glyph.texels.top() * scale);
            const float right = float(glyph.texels.right() * scale);
            const float bottom = float(glyph.texels.bottom() * scale);
            const GlyphInk &ink = glyph.color ? colorInk : textInk;
            const uchar fieldFlag = glyph.field ? 255 : 0;
            const uchar colorFlag = glyph.color ? 255 : 0;
            const quint32 first = quint32(batch.vertices.size());
            batch.vertices.push_back({float(quad.left()), float(quad.top()), left, top, ink.r, ink.g, ink.b, ink.a,
                                      fieldFlag, colorFlag, 0, 0});
            batch.vertices.push_back({float(quad.right()), float(quad.top()), right, top, ink.r, ink.g, ink.b, ink.a,
                                      fieldFlag, colorFlag, 0, 0});
            batch.vertices.push_back({float(quad.left()), float(quad.bottom()), left, bottom, ink.r, ink.g, ink.b,
                                      ink.a, fieldFlag, colorFlag, 0, 0});
            batch.vertices.push_back({float(quad.right()), float(quad.bottom()), right, bottom, ink.r, ink.g, ink.b,
                                      ink.a, fieldFlag, colorFlag, 0, 0});
            emitQuadIndices(batch.indices, first);
        }
    }
}

void appendBatchTranslated(GlyphBatch &dest, const GlyphBatch &src, float dx, float dy)
{
    if (src.isEmpty()) return;
    const quint32 base = quint32(dest.vertices.size());
    const qsizetype oldVerts = dest.vertices.size();
    dest.vertices.resize(oldVerts + src.vertices.size());
    GlyphVertex *dstVerts = dest.vertices.data() + oldVerts;
    for (qsizetype i = 0; i < src.vertices.size(); ++i) {
        GlyphVertex v = src.vertices.at(i);
        v.x += dx;
        v.y += dy;
        dstVerts[i] = v;
    }
    const qsizetype oldIdx = dest.indices.size();
    dest.indices.resize(oldIdx + src.indices.size());
    quint32 *dstIdx = dest.indices.data() + oldIdx;
    for (qsizetype i = 0; i < src.indices.size(); ++i) {
        dstIdx[i] = base + src.indices.at(i);
    }
}

QTextCharFormat charFormatFromVariant(const QVariant &value)
{
    const QTextFormat textFormat = value.value<QTextFormat>();
    if (textFormat.isCharFormat()) return textFormat.toCharFormat();
    return value.value<QTextCharFormat>();
}

void appendIndentGuides(GlyphBatch &batch, qreal rowY, qreal lineHeight, int indentCols, int tab, qreal spaceAdvance,
                        int activeGuideLevel, bool isActiveBlock, const QColor &underlayColor, const QColor &textColor,
                        const QColor &selectionColor, qreal dpr, qreal hairline, const GlyphAtlas &atlas)
{
    const int levels = indentCols / tab;
    if (levels <= 1) return;
    const bool dark = isDarkSurface(underlayColor);
    const QColor normalGuide = withAlpha(textColor, dark ? 0.065 : 0.08);
    const QColor activeGuide = withAlpha(selectionColor, dark ? 0.65 : 0.55);
    // Skip column 0 to avoid a second vertical rule beside the gutter.
    for (int lv = 1; lv < levels; ++lv) {
        const qreal x = snapToPixel(lv * tab * spaceAdvance, dpr);
        const bool highlight = isActiveBlock && (lv == activeGuideLevel - 1);
        appendSolidRect(batch, QRectF(x, rowY, hairline, lineHeight), highlight ? activeGuide : normalGuide, atlas);
    }
}

} // namespace

struct CodeViewportItem::CachedLine {
    QString text;
    int sliceStart = 0;
    int sliceLength = -1;
    quint64 configEpoch = 0;
    int tabWidth = 0;
    qreal spaceAdvance = 0.0;
    quint64 lastUsed = 0;
    std::shared_ptr<QTextLayout> layout;
};

struct CodeViewportItem::PreparedTextRow {
    QString text;
    int sliceStart = 0;
    int sliceLength = -1;
    quint64 lastUsed = 0;
    QColor color;
    qreal textTopOffset = 0.0;
    std::shared_ptr<const GlyphAtlas> atlas;
    GlyphBatch batch;
};

CodeViewportItem::CodeViewportItem(QQuickItem *parent) : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
    setAcceptHoverEvents(true);
    setFlag(ItemAcceptsInputMethod, true);

    m_blinkTimer.setInterval(kCursorBlinkIntervalMs);
    connect(&m_blinkTimer, &QTimer::timeout, this, [this]() {
        if (m_lastInputTimer.isValid() && m_lastInputTimer.elapsed() >= kCursorBlinkHoldMs) {
            m_blinkTimer.stop();
            if (!m_cursorVisible) {
                m_cursorVisible = true;
                scheduleRepaint(DirtyCursor);
            }
            return;
        }
        m_cursorVisible = !m_cursorVisible;
        scheduleRepaint(DirtyCursor);
    });

    m_autoScrollTimer.setInterval(kAutoScrollIntervalMs);
    connect(&m_autoScrollTimer, &QTimer::timeout, this, &CodeViewportItem::stepAutoScroll);

    m_lastInputTimer.start();
    updateMetrics();
    scheduleRepaint(DirtyRows | DirtyChrome | DirtyCursor);
}

CodeViewportItem::~CodeViewportItem() = default;

void CodeViewportItem::scheduleRepaint(quint32 flags)
{
    if ((flags & DirtyCache) != 0) {
        invalidateLayoutCache();
    }
    m_dirty |= flags;
    polish();
}

void CodeViewportItem::setMode(const QString &mode)
{
    if (m_mode == mode) {
        return;
    }
    m_mode = mode;
    resetPointerInteraction();
    clearPreedit();
    clearDiffSelection();
    invalidateLayoutCache();
    rebuildDiffRows();
    recomputeContentBounds();
    syncInputMethodState();
    syncBlinkTimer();
    emit modeChanged();
    scheduleRepaint(DirtyCache | DirtyRows | DirtyChrome | DirtyCursor);
}

void CodeViewportItem::setController(EditorController *controller)
{
    if (m_controller == controller) {
        return;
    }
    if (m_controller) {
        disconnect(m_controller, nullptr, this, nullptr);
    }
    resetPointerInteraction();
    clearPreedit();
    invalidateLayoutCache();
    m_controller = controller;
    if (m_controller) {
        connect(m_controller, &EditorController::documentMetricsChanged, this, [this]() {
            recomputeContentBounds();
            scheduleRepaint(DirtyRows | DirtyChrome | DirtyCursor);
        });
        connect(m_controller, &EditorController::tabWidthChanged, this, [this]() {
            recomputeContentBounds();
            scheduleRepaint(DirtyCache | DirtyRows | DirtyChrome | DirtyCursor);
        });
        connect(m_controller, &EditorController::repaintRequested, this, [this]() {
            resetCursorBlink();
            scheduleRepaint(DirtyRows | DirtyCursor);
        });
        connect(m_controller, &EditorController::cursorVisualChanged, this, [this]() {
            resetCursorBlink();
            const int curLine = m_controller->cursorLine();
            const bool hasSel = m_controller->hasSelection();
            const bool needsRows = !m_preparedValid || curLine != m_builtCursorLine || hasSel || m_builtHasSelection
                || !m_preeditText.isEmpty();
            scheduleRepaint(needsRows ? (DirtyRows | DirtyCursor) : DirtyCursor);
        });
        connect(m_controller, &EditorController::gitDiffChanged, this, [this]() { scheduleRepaint(DirtyRows); });
        connect(m_controller, &EditorController::cursorInfoChanged, this, [this]() { emit selectionChanged(); });
        connect(m_controller, &EditorController::readOnlyChanged, this, [this]() {
            syncInputMethodState();
            syncBlinkTimer();
            scheduleRepaint(DirtyCursor);
        });
        connect(m_controller, &EditorController::scrollToCursorRequested, this, &CodeViewportItem::ensureCursorVisible);
    }
    syncInputMethodState();
    recomputeContentBounds();
    syncBlinkTimer();
    emit controllerChanged();
    emit selectionChanged();
    scheduleRepaint(DirtyCache | DirtyRows | DirtyChrome | DirtyCursor);
}

void CodeViewportItem::setDiffLines(const QVariantList &lines)
{
    m_diffLines = lines;
    clearDiffSelection();
    invalidateLayoutCache();
    rebuildDiffRows();
    recomputeContentBounds();
    emit diffLinesChanged();
    scheduleRepaint(DirtyCache | DirtyRows | DirtyChrome | DirtyCursor);
}

void CodeViewportItem::setOpenPath(const QString &path)
{
    if (m_openPath == path) {
        return;
    }
    m_openPath = path;
    emit openPathChanged();
}

void CodeViewportItem::setInteractiveLines(bool interactive)
{
    if (m_interactiveLines == interactive) {
        return;
    }
    m_interactiveLines = interactive;
    emit interactiveLinesChanged();
}

void CodeViewportItem::setCodeFont(const QFont &font)
{
    if (m_codeFont == font) {
        return;
    }
    m_codeFont = font;
    updateMetrics();
    recomputeContentBounds();
    emit metricsChanged();
    scheduleRepaint(DirtyCache | DirtyRows | DirtyChrome | DirtyCursor);
}

void CodeViewportItem::setLineHeightMultiplier(qreal multiplier)
{
    const qreal clamped = std::max(1.0, multiplier);
    if (qFuzzyCompare(m_lineHeightMultiplier, clamped)) {
        return;
    }
    m_lineHeightMultiplier = clamped;
    updateMetrics();
    recomputeContentBounds();
    emit metricsChanged();
    scheduleRepaint(DirtyRows | DirtyChrome | DirtyCursor);
}

void CodeViewportItem::setTabWidth(int width)
{
    const int clamped = std::clamp(width, 1, 8);
    if (m_tabWidth == clamped) {
        return;
    }
    m_tabWidth = clamped;
    if (m_mode != QLatin1String("editor")) {
        rebuildDiffRows();
    }
    recomputeContentBounds();
    emit metricsChanged();
    scheduleRepaint(DirtyCache | DirtyRows | DirtyChrome | DirtyCursor);
}

void CodeViewportItem::setMaxImplicitHeight(int height)
{
    const int clamped = std::max(0, height);
    if (m_maxImplicitHeight == clamped) {
        return;
    }
    m_maxImplicitHeight = clamped;
    recomputeContentBounds();
    emit contentMetricsChanged();
}

void CodeViewportItem::setEmptyHeight(int height)
{
    const int clamped = std::max(0, height);
    if (m_emptyHeight == clamped) {
        return;
    }
    m_emptyHeight = clamped;
    recomputeContentBounds();
    emit contentMetricsChanged();
}

void CodeViewportItem::setReduceMotion(bool reduce)
{
    if (m_reduceMotion == reduce) {
        return;
    }
    m_reduceMotion = reduce;
    syncBlinkTimer();
    emit reduceMotionChanged();
    scheduleRepaint(DirtyCursor);
}

void CodeViewportItem::setContentX(qreal x)
{
    const qreal maxX = std::max<qreal>(0.0, m_contentWidth - width());
    const qreal clamped = std::clamp(x, 0.0, maxX);
    if (qFuzzyCompare(m_contentX + 1.0, clamped + 1.0)) {
        return;
    }
    m_contentX = clamped;
    emit contentXChanged();
    scheduleRepaint(DirtyScroll | DirtyCursor);
}

void CodeViewportItem::setContentY(qreal y)
{
    const qreal maxY = std::max<qreal>(0.0, m_contentHeight - height());
    const qreal clamped = std::clamp(y, 0.0, maxY);
    if (qFuzzyCompare(m_contentY + 1.0, clamped + 1.0)) {
        return;
    }
    m_contentY = clamped;
    emit contentYChanged();
    scheduleRepaint(DirtyScroll | DirtyCursor);
}

int CodeViewportItem::visualRowCount() const
{
    if (m_mode == QLatin1String("editor")) {
        return m_controller ? m_controller->lineCount() : 0;
    }
    if (m_mode == QLatin1String("split")) {
        return int(m_splitRows.size());
    }
    return int(m_unifiedRows.size());
}

bool CodeViewportItem::hasSelection() const
{
    if (m_mode == QLatin1String("editor")) {
        return m_controller && m_controller->hasSelection();
    }
    return hasDiffSelection();
}

#define DEFINE_COLOR_SETTER(Name, Member)                                                                              \
    void CodeViewportItem::set##Name(const QColor &c)                                                                  \
    {                                                                                                                  \
        if (Member == c) return;                                                                                       \
        Member = c;                                                                                                    \
        emit colorsChanged();                                                                                          \
        scheduleRepaint(DirtyRows | DirtyChrome | DirtyCursor);                                                        \
    }

DEFINE_COLOR_SETTER(UnderlayColor, m_underlayColor)
DEFINE_COLOR_SETTER(TextColor, m_textColor)
DEFINE_COLOR_SETTER(GutterTextColor, m_gutterTextColor)
DEFINE_COLOR_SETTER(GutterActiveTextColor, m_gutterActiveTextColor)
DEFINE_COLOR_SETTER(BorderColor, m_borderColor)
DEFINE_COLOR_SETTER(CurrentLineColor, m_currentLineColor)
DEFINE_COLOR_SETTER(SelectionColor, m_selectionColor)
DEFINE_COLOR_SETTER(CursorColor, m_cursorColor)
DEFINE_COLOR_SETTER(SearchMatchColor, m_searchMatchColor)
DEFINE_COLOR_SETTER(SearchCurrentColor, m_searchCurrentColor)
DEFINE_COLOR_SETTER(GitAddedColor, m_gitAddedColor)
DEFINE_COLOR_SETTER(GitModifiedColor, m_gitModifiedColor)
DEFINE_COLOR_SETTER(GitDeletedColor, m_gitDeletedColor)
DEFINE_COLOR_SETTER(DiffAddTintColor, m_diffAddTintColor)
DEFINE_COLOR_SETTER(DiffDeleteTintColor, m_diffDeleteTintColor)

#undef DEFINE_COLOR_SETTER

int CodeViewportItem::effectiveTabWidth() const
{
    if (m_mode == QLatin1String("editor") && m_controller) {
        return m_controller->tabWidth();
    }
    return m_tabWidth;
}

qreal CodeViewportItem::topPadding() const
{
    return m_mode == QLatin1String("editor") ? kEditorTopPadding : kDiffTopPadding;
}

qreal CodeViewportItem::bottomPadding() const
{
    return m_mode == QLatin1String("editor") ? kEditorBottomPadding : kDiffBottomPadding;
}

qreal CodeViewportItem::codeLeftPadding() const
{
    return kCodeLeftPadding;
}

qreal CodeViewportItem::codeRightPadding() const
{
    return kCodeRightPadding;
}

qreal CodeViewportItem::gutterWidthForMode() const
{
    if (m_mode == QLatin1String("editor")) {
        const int lines = std::max(1, visualRowCount());
        const int digits = std::max(kEditorGutterMinDigits, digitCount(lines));
        return std::ceil(kEditorGutterLeadingPad + digits * m_digitAdvance + kEditorGutterTrailingPad);
    }
    const int digits = std::max(3, digitCount(m_diffMaxLineNumber));
    const qreal singleCol = std::max<qreal>(36.0, std::ceil(8.0 + digits * m_digitAdvance + 10.0));
    if (m_mode == QLatin1String("unified")) {
        return std::ceil(kGitStripeWidth + singleCol * 2.0 + 2.0);
    }
    return std::ceil(kGitStripeWidth + singleCol);
}

void CodeViewportItem::rebuildDiffRows()
{
    m_unifiedRows.clear();
    m_splitRows.clear();
    m_diffMaxColumns = 0;
    m_diffMaxLineNumber = 1;

    if (m_mode == QLatin1String("editor") || m_diffLines.isEmpty()) {
        return;
    }

    const int tab = effectiveTabWidth();
    m_unifiedRows.reserve(m_diffLines.size());
    for (const QVariant &entry : m_diffLines) {
        const QVariantMap map = entry.toMap();
        UnifiedRow row;
        row.kind = map.value(QStringLiteral("kind")).toString();
        row.oldLine = map.value(QStringLiteral("oldLine")).toInt();
        row.newLine = map.value(QStringLiteral("newLine")).toInt();
        if (row.kind == QLatin1String("delete")) {
            row.text = map.value(QStringLiteral("oldText")).toString();
        } else {
            row.text = map.value(QStringLiteral("newText")).toString();
        }
        m_diffMaxLineNumber = std::max({m_diffMaxLineNumber, row.oldLine, row.newLine});
        m_diffMaxColumns = std::max(m_diffMaxColumns, TextBuffer::expandedColumns(row.text, tab));
        m_unifiedRows.push_back(std::move(row));
    }

    if (m_mode != QLatin1String("split")) {
        return;
    }

    int idx = 0;
    while (idx < m_unifiedRows.size()) {
        const UnifiedRow &item = m_unifiedRows.at(idx);
        if (item.kind != QLatin1String("delete")) {
            SplitRow pair;
            pair.oldLine = item.oldLine;
            pair.newLine = item.newLine;
            if (item.kind == QLatin1String("add")) {
                pair.newText = item.text;
                pair.newChanged = true;
            } else {
                pair.oldText = item.text;
                pair.newText = item.text;
            }
            m_splitRows.push_back(std::move(pair));
            ++idx;
            continue;
        }

        const int delStart = idx;
        while (idx < m_unifiedRows.size() && m_unifiedRows.at(idx).kind == QLatin1String("delete")) {
            ++idx;
        }
        const int delEnd = idx;
        const int addStart = idx;
        while (idx < m_unifiedRows.size() && m_unifiedRows.at(idx).kind == QLatin1String("add")) {
            ++idx;
        }
        const int addEnd = idx;
        const int delCount = delEnd - delStart;
        const int addCount = addEnd - addStart;
        const int paired = std::max(delCount, addCount);
        for (int p = 0; p < paired; ++p) {
            SplitRow pair;
            if (p < delCount) {
                const UnifiedRow &oldItem = m_unifiedRows.at(delStart + p);
                pair.oldLine = oldItem.oldLine;
                pair.oldText = oldItem.text;
                pair.oldChanged = true;
            }
            if (p < addCount) {
                const UnifiedRow &newItem = m_unifiedRows.at(addStart + p);
                pair.newLine = newItem.newLine;
                pair.newText = newItem.text;
                pair.newChanged = true;
            }
            m_splitRows.push_back(std::move(pair));
        }
    }
}

void CodeViewportItem::updateMetrics()
{
    const QFontMetricsF fm(m_codeFont);
    m_fontHeight = std::max<qreal>(12.0, fm.height());
    m_codeAscent = fm.ascent();
    m_lineHeight = std::max<qreal>(20.0, std::ceil(m_fontHeight * std::max<qreal>(1.0, m_lineHeightMultiplier)));
    m_spaceAdvance = std::max<qreal>(4.0, fm.horizontalAdvance(QLatin1Char(' ')));
    m_digitAdvance = std::max<qreal>(4.0, fm.horizontalAdvance(QLatin1Char('0')));

    QFont gutterFont = m_codeFont;
    if (m_codeFont.pixelSize() > 0) {
        gutterFont.setPixelSize(std::max(10, m_codeFont.pixelSize() - 1));
    } else {
        gutterFont.setPointSizeF(
            std::max<qreal>(9.0, m_codeFont.pointSizeF() > 0 ? m_codeFont.pointSizeF() - 0.5 : 12.0));
    }
    m_normalGutterFont = gutterFont;
    m_normalGutterFont.setWeight(QFont::Normal);
    m_activeGutterFont = gutterFont;
    m_activeGutterFont.setWeight(QFont::Medium);
    invalidateLayoutCache();
}

void CodeViewportItem::recomputeContentBounds()
{
    const int rows = visualRowCount();
    const qreal gutterW = gutterWidthForMode();

    const qreal newContentHeight = rows > 0 ? (rows * m_lineHeight + topPadding() + bottomPadding()) : m_emptyHeight;
    const int maxCols =
        (m_mode == QLatin1String("editor")) ? (m_controller ? m_controller->maxColumns() : 0) : m_diffMaxColumns;

    qreal newContentWidth = width();
    const qreal textExtent = std::ceil(maxCols * m_spaceAdvance) + codeLeftPadding() + codeRightPadding();
    if (m_mode == QLatin1String("split")) {
        const qreal paneW = std::max<qreal>(1.0, std::floor((width() - 1.0) * 0.5));
        const qreal neededPane = gutterW + textExtent;
        newContentWidth = std::max(width(), width() + std::max<qreal>(0.0, neededPane - paneW));
    } else {
        newContentWidth = std::max(width(), gutterW + textExtent);
    }

    const qreal nextImplicit =
        (m_maxImplicitHeight > 0) ? std::min<qreal>(m_maxImplicitHeight, newContentHeight) : newContentHeight;
    setImplicitHeight(nextImplicit);

    const bool changed = !qFuzzyCompare(m_contentHeight + 1.0, newContentHeight + 1.0)
        || !qFuzzyCompare(m_contentWidth + 1.0, newContentWidth + 1.0)
        || !qFuzzyCompare(m_pinnedLeftInset + 1.0, gutterW + 1.0)
        || !qFuzzyCompare(m_lastReportedLineHeight + 1.0, m_lineHeight + 1.0) || m_lastReportedRowCount != rows;
    m_pinnedLeftInset = gutterW;
    m_contentHeight = newContentHeight;
    m_contentWidth = newContentWidth;
    m_lastReportedLineHeight = m_lineHeight;
    m_lastReportedRowCount = rows;
    clampScroll();
    if (changed) {
        emit contentMetricsChanged();
    }
}

void CodeViewportItem::clampScroll()
{
    const qreal maxX = std::max<qreal>(0.0, m_contentWidth - width());
    const qreal maxY = std::max<qreal>(0.0, m_contentHeight - height());
    const qreal nextX = std::clamp(m_contentX, 0.0, maxX);
    const qreal nextY = std::clamp(m_contentY, 0.0, maxY);
    if (!qFuzzyCompare(nextX + 1.0, m_contentX + 1.0)) {
        m_contentX = nextX;
        emit contentXChanged();
    }
    if (!qFuzzyCompare(nextY + 1.0, m_contentY + 1.0)) {
        m_contentY = nextY;
        emit contentYChanged();
    }
}

void CodeViewportItem::invalidateLayoutCache()
{
    ++m_layoutConfigEpoch;
    m_layoutCache.clear();
    m_preparedCodeRows.clear();
    m_gutterDigits[0].atlas.reset();
    m_gutterDigits[1].atlas.reset();
    m_preparedValid = false;
}

std::shared_ptr<CodeViewportItem::CachedLine> CodeViewportItem::cachedLine(int row, int side, const QString &text) const
{
    return cachedLineSlice(row, side, text, 0, int(text.size()));
}

std::shared_ptr<CodeViewportItem::CachedLine>
CodeViewportItem::cachedLineSlice(int row, int side, const QString &fullText, int sliceStart, int sliceEnd) const
{
    const int fullLen = int(fullText.size());
    const int clampedStart = std::clamp(sliceStart, 0, fullLen);
    const int clampedEnd = std::clamp(sliceEnd, clampedStart, fullLen);
    const bool isFull = (clampedStart == 0 && clampedEnd == fullLen);
    const int sliceLen = isFull ? -1 : (clampedEnd - clampedStart);
    const QStringView sliceView = isFull ? QStringView(fullText) : QStringView(fullText).sliced(clampedStart, sliceLen);
    const int tab = effectiveTabWidth();

    const quint64 key = (quint64(std::max(0, row)) << 1) | quint64(side & 1);
    const auto it = m_layoutCache.constFind(key);
    if (it != m_layoutCache.constEnd() && it.value()->configEpoch == m_layoutConfigEpoch && it.value()->tabWidth == tab
        && nearlyEqual(it.value()->spaceAdvance, m_spaceAdvance) && it.value()->sliceStart == clampedStart
        && it.value()->sliceLength == sliceLen && QStringView(it.value()->text) == sliceView) {
        it.value()->lastUsed = ++m_cacheUseTick;
        return it.value();
    }
    if (m_layoutCache.size() >= kMaxLayoutCacheEntries) {
        evictOldestHalf(m_layoutCache, [](const std::shared_ptr<CachedLine> &item) { return item->lastUsed; });
    }
    auto entry = std::make_shared<CachedLine>();
    entry->text = isFull ? fullText : sliceView.toString();
    entry->sliceStart = clampedStart;
    entry->sliceLength = sliceLen;
    entry->configEpoch = m_layoutConfigEpoch;
    entry->tabWidth = tab;
    entry->spaceAdvance = m_spaceAdvance;
    entry->lastUsed = ++m_cacheUseTick;
    entry->layout = std::make_shared<QTextLayout>(entry->text, m_codeFont);
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    option.setTabStopDistance(tab * m_spaceAdvance);
    entry->layout->setTextOption(option);
    entry->layout->beginLayout();
    entry->layout->createLine();
    entry->layout->endLayout();
    m_layoutCache.insert(key, entry);
    return entry;
}

std::shared_ptr<QTextLayout> CodeViewportItem::layoutForLine(int row, int side, const QString &text) const
{
    return cachedLine(row, side, text)->layout;
}

const CodeViewportItem::PreparedTextRow &CodeViewportItem::preparedCodeRow(int row, int side, const QString &text,
                                                                           const QColor &color, qreal textTopOffset,
                                                                           int sliceStart, int sliceEnd)
{
    const int fullLen = int(text.size());
    const int clampedStart = std::clamp(sliceStart, 0, fullLen);
    const int clampedEnd = (sliceEnd < 0) ? fullLen : std::clamp(sliceEnd, clampedStart, fullLen);
    const bool isFull = (clampedStart == 0 && clampedEnd == fullLen);
    const int sliceLen = isFull ? -1 : (clampedEnd - clampedStart);
    const QStringView sliceView = isFull ? QStringView(text) : QStringView(text).sliced(clampedStart, sliceLen);

    const quint64 key = (quint64(std::max(0, row)) << 1) | quint64(side & 1);
    const std::shared_ptr<const GlyphAtlas> currentAtlas = m_glyphCache->atlas();
    auto it = m_preparedCodeRows.find(key);
    if (it != m_preparedCodeRows.end() && it->sliceStart == clampedStart && it->sliceLength == sliceLen
        && QStringView(it->text) == sliceView && it->color == color && it->atlas == currentAtlas
        && nearlyEqual(it->textTopOffset, textTopOffset)) {
        it->lastUsed = ++m_cacheUseTick;
        return *it;
    }
    if (m_preparedCodeRows.size() >= kMaxPreparedRowEntries) {
        evictOldestHalf(m_preparedCodeRows, [](const PreparedTextRow &item) { return item.lastUsed; });
    }
    PreparedTextRow prepared;
    prepared.text = isFull ? text : sliceView.toString();
    prepared.sliceStart = clampedStart;
    prepared.sliceLength = sliceLen;
    prepared.lastUsed = ++m_cacheUseTick;
    prepared.color = color;
    prepared.textTopOffset = textTopOffset;
    const auto entry = cachedLineSlice(row, side, text, clampedStart, clampedEnd);
    for (int attempt = 0; attempt < kMaxAtlasRolloverRetries; ++attempt) {
        const std::shared_ptr<const GlyphAtlas> beforeAtlas = m_glyphCache->atlas();
        prepared.batch.clear();
        appendTextLayout(prepared.batch, *entry->layout, QPointF(0.0, textTopOffset), color, *m_glyphCache);
        if (m_glyphCache->atlas() == beforeAtlas) {
            break;
        }
    }
    prepared.atlas = m_glyphCache->atlas();
    return *m_preparedCodeRows.insert(key, std::move(prepared));
}

const CodeViewportItem::GutterDigitSet &CodeViewportItem::ensureGutterDigits(bool active)
{
    GutterDigitSet &set = m_gutterDigits[active ? 1 : 0];
    const std::shared_ptr<const GlyphAtlas> currentAtlas = m_glyphCache->atlas();
    if (set.atlas && set.atlas == currentAtlas) {
        return set;
    }
    const QFont &font = active ? m_activeGutterFont : m_normalGutterFont;
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    const auto populate = [&]() {
        for (int d = 0; d < kGutterDigitCount; ++d) {
            GutterDigitGlyph &dg = set.digits[d];
            dg = GutterDigitGlyph{};
            QTextLayout layout(QString(QLatin1Char('0' + d)), font);
            layout.setTextOption(option);
            layout.beginLayout();
            const QTextLine line = layout.createLine();
            layout.endLayout();
            if (!line.isValid()) {
                continue;
            }
            dg.advance = line.naturalTextWidth();
            const QList<QGlyphRun> runs = layout.glyphRuns();
            if (runs.isEmpty()) {
                continue;
            }
            const QGlyphRun &run = runs.constFirst();
            const QList<quint32> indexes = run.glyphIndexes();
            const QList<QPointF> positions = run.positions();
            if (indexes.isEmpty() || positions.isEmpty()) {
                continue;
            }
            const QRawFont raw = run.rawFont();
            const int fontId = m_glyphCache->fontIndex(raw);
            const GlyphMetrics &glyph = m_glyphCache->glyph(fontId, raw, indexes.at(0));
            if (glyph.texels.isNull()) {
                continue;
            }
            dg.quad = glyph.quad.translated(positions.at(0) - QPointF(0.0, line.ascent()));
            dg.texels = glyph.texels;
            dg.field = glyph.field;
            dg.color = glyph.color;
            dg.valid = true;
        }
    };
    for (int attempt = 0; attempt < kMaxAtlasRolloverRetries; ++attempt) {
        const std::shared_ptr<const GlyphAtlas> beforeAtlas = m_glyphCache->atlas();
        populate();
        if (m_glyphCache->atlas() == beforeAtlas) {
            break;
        }
    }
    set.atlas = m_glyphCache->atlas();
    return set;
}

void CodeViewportItem::appendGutterNumber(GlyphBatch &batch, int lineNumber, bool active, const QColor &color,
                                          qreal rightEdge, qreal baselineY, qreal dpr)
{
    if (!color.isValid() || color.alpha() == 0) {
        return;
    }
    const GutterDigitSet &set = ensureGutterDigits(active);
    if (!set.atlas) {
        return;
    }
    int digits[kMaxIntDigits];
    int count = 0;
    int value = std::max(0, lineNumber);
    do {
        digits[count++] = value % kGutterDigitCount;
        value /= kGutterDigitCount;
    } while (value > 0 && count < kMaxIntDigits);

    qreal totalAdvance = 0.0;
    for (int i = 0; i < count; ++i) {
        totalAdvance += set.digits[digits[i]].advance;
    }

    const GlyphAtlas &atlas = *set.atlas;
    const qreal maskScale = 1.0 / atlas.size(GlyphAtlas::Page::Mask);
    const qreal colorScale = 1.0 / atlas.size(GlyphAtlas::Page::Color);
    const GlyphInk textInk = span::graphics::premultiplyColor(color);
    const GlyphInk colorInk{uchar(color.alpha()), uchar(color.alpha()), uchar(color.alpha()), uchar(color.alpha())};

    qreal x = snapToPixel(rightEdge - totalAdvance, dpr);
    for (int i = count - 1; i >= 0; --i) {
        const GutterDigitGlyph &dg = set.digits[digits[i]];
        if (dg.valid) {
            const qreal scale = dg.color ? colorScale : maskScale;
            const QRectF quad = dg.quad.translated(x, baselineY);
            const float left = float(dg.texels.left() * scale);
            const float top = float(dg.texels.top() * scale);
            const float right = float(dg.texels.right() * scale);
            const float bottom = float(dg.texels.bottom() * scale);
            const GlyphInk &ink = dg.color ? colorInk : textInk;
            const uchar fieldFlag = dg.field ? 255 : 0;
            const uchar colorFlag = dg.color ? 255 : 0;
            const quint32 first = quint32(batch.vertices.size());
            batch.vertices.push_back({float(quad.left()), float(quad.top()), left, top, ink.r, ink.g, ink.b, ink.a,
                                      fieldFlag, colorFlag, 0, 0});
            batch.vertices.push_back({float(quad.right()), float(quad.top()), right, top, ink.r, ink.g, ink.b, ink.a,
                                      fieldFlag, colorFlag, 0, 0});
            batch.vertices.push_back({float(quad.left()), float(quad.bottom()), left, bottom, ink.r, ink.g, ink.b,
                                      ink.a, fieldFlag, colorFlag, 0, 0});
            batch.vertices.push_back({float(quad.right()), float(quad.bottom()), right, bottom, ink.r, ink.g, ink.b,
                                      ink.a, fieldFlag, colorFlag, 0, 0});
            emitQuadIndices(batch.indices, first);
        }
        x += dg.advance;
    }
}

qreal CodeViewportItem::caretXForEditorLine(int row, const QString &lineStr, int colIndex, qreal viewLeftX,
                                            qreal viewRightX) const
{
    const int clampedCol = std::clamp(colIndex, 0, int(lineStr.size()));
    if (int(lineStr.size()) <= kLongLineThreshold) {
        const auto layout = layoutForLine(row, 0, lineStr);
        return layout->lineCount() > 0 ? layout->lineAt(0).cursorToX(clampedCol) : 0.0;
    }
    const int tab = effectiveTabWidth();
    LongLineSlice slice = computeLongLineSlice(lineStr, viewLeftX, viewRightX, tab, m_spaceAdvance);
    if (clampedCol < slice.startChar || clampedCol > slice.endChar) {
        const qreal approxX = visualXForChar(lineStr, clampedCol, tab, m_spaceAdvance);
        slice = computeLongLineSlice(lineStr, approxX, approxX, tab, m_spaceAdvance);
    }
    const auto entry = cachedLineSlice(row, 0, lineStr, slice.startChar, slice.endChar);
    const int localCol = std::clamp(clampedCol - slice.startChar, 0, slice.endChar - slice.startChar);
    return slice.originX + (entry->layout->lineCount() > 0 ? entry->layout->lineAt(0).cursorToX(localCol) : 0.0);
}

void CodeViewportItem::positionAtLine(int oneBasedLine)
{
    const int rows = visualRowCount();
    if (rows <= 0) {
        return;
    }
    const int clamped = std::clamp(oneBasedLine, 1, rows);
    const qreal lineTop = topPadding() + (clamped - 1) * m_lineHeight;
    const qreal targetY = std::max<qreal>(0.0, lineTop - height() * 0.25);
    setContentY(targetY);
    if (m_mode == QLatin1String("editor") && m_controller) {
        m_controller->setCursorPosition(clamped, 1, false);
    }
    scheduleRepaint(DirtyScroll | DirtyCursor);
}

void CodeViewportItem::ensureCursorVisible()
{
    if (m_mode != QLatin1String("editor") || !m_controller || !m_controller->hasDocument()) {
        return;
    }
    const qreal gutterW = gutterWidthForMode();
    if (width() <= gutterW + codeLeftPadding() + codeRightPadding() || height() <= topPadding() + bottomPadding()) {
        return;
    }
    const int line = m_controller->cursorLine();
    const int col = m_controller->cursorColumn();
    const qreal rowTop = topPadding() + (line - 1) * m_lineHeight;
    const qreal rowBottom = rowTop + m_lineHeight;

    if (rowTop < m_contentY + topPadding()) {
        setContentY(std::max<qreal>(0.0, rowTop - topPadding()));
    } else if (rowBottom > m_contentY + height() - bottomPadding()) {
        setContentY(rowBottom - height() + bottomPadding());
    }

    const qreal visibleCodeW = width() - gutterW - codeLeftPadding() - codeRightPadding();
    const QString lineStr = m_controller->lineText(line);
    const int passes = int(lineStr.size()) > kLongLineThreshold ? kMaxEnsureCursorScrollPasses : 1;
    const qreal marginX = m_spaceAdvance * 4.0;
    for (int pass = 0; pass < passes; ++pass) {
        const qreal viewLeftX = std::max<qreal>(0.0, m_contentX - codeLeftPadding());
        const qreal caretX = caretXForEditorLine(line - 1, lineStr, col - 1, viewLeftX,
                                                 viewLeftX + std::max<qreal>(0.0, width() - gutterW));
        const qreal prevX = m_contentX;
        if (caretX < m_contentX) {
            setContentX(std::max<qreal>(0.0, caretX - marginX));
        } else if (caretX > m_contentX + visibleCodeW) {
            setContentX(caretX - visibleCodeW + marginX);
        }
        if (qFuzzyCompare(m_contentX + 1.0, prevX + 1.0)) {
            break;
        }
    }
    scheduleRepaint(DirtyScroll | DirtyCursor);
}

void CodeViewportItem::undo()
{
    if (m_mode == QLatin1String("editor") && m_controller) {
        m_controller->undo();
    }
}

void CodeViewportItem::redo()
{
    if (m_mode == QLatin1String("editor") && m_controller) {
        m_controller->redo();
    }
}

void CodeViewportItem::cut()
{
    if (m_mode != QLatin1String("editor") || !m_controller) {
        return;
    }
    const QString text = m_controller->cutSelection();
    if (!text.isEmpty() && QGuiApplication::clipboard()) {
        QGuiApplication::clipboard()->setText(text);
    }
}

void CodeViewportItem::copySelection()
{
    if (!QGuiApplication::clipboard()) {
        return;
    }
    if (m_mode == QLatin1String("editor")) {
        if (!m_controller) {
            return;
        }
        const QString text = m_controller->copySelectionOrLine();
        if (!text.isEmpty()) {
            QGuiApplication::clipboard()->setText(text);
        }
        return;
    }
    const QString text = selectedDiffText();
    if (!text.isEmpty()) {
        QGuiApplication::clipboard()->setText(text);
    }
}

void CodeViewportItem::pasteClipboard()
{
    if (m_mode != QLatin1String("editor") || !m_controller || !QGuiApplication::clipboard()) {
        return;
    }
    const QString text = QGuiApplication::clipboard()->text();
    if (!text.isEmpty()) {
        m_controller->insertText(text, false);
    }
}

void CodeViewportItem::selectAll()
{
    if (m_mode == QLatin1String("editor") && m_controller) {
        m_controller->selectAll();
        return;
    }
    const int rows = visualRowCount();
    if (rows <= 0) {
        return;
    }
    if (m_mode == QLatin1String("split")) {
        const bool hasOldText = std::any_of(m_splitRows.cbegin(), m_splitRows.cend(),
                                            [](const SplitRow &row) { return !row.oldText.isEmpty(); });
        const bool hasNewText = std::any_of(m_splitRows.cbegin(), m_splitRows.cend(),
                                            [](const SplitRow &row) { return !row.newText.isEmpty(); });
        if (m_diffSelectionSide != 0 && m_diffSelectionSide != 1) {
            m_diffSelectionSide = 0;
        }
        if (m_diffSelectionSide == 0 && !hasOldText && hasNewText) {
            m_diffSelectionSide = 1;
        } else if (m_diffSelectionSide == 1 && !hasNewText && hasOldText) {
            m_diffSelectionSide = 0;
        }
    } else {
        m_diffSelectionSide = 0;
    }
    m_diffAnchorRow = 0;
    m_diffAnchorCol = 0;
    m_diffCursorRow = rows - 1;
    const QString lastText = (m_mode == QLatin1String("split"))
        ? (m_diffSelectionSide == 1 ? m_splitRows.last().newText : m_splitRows.last().oldText)
        : m_unifiedRows.last().text;
    m_diffCursorCol = int(lastText.size());
    emit selectionChanged();
    scheduleRepaint(DirtyRows);
}

void CodeViewportItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (!qFuzzyCompare(newGeometry.width() + 1.0, oldGeometry.width() + 1.0)
        || !qFuzzyCompare(newGeometry.height() + 1.0, oldGeometry.height() + 1.0)) {
        recomputeContentBounds();
        scheduleRepaint(DirtyRows | DirtyChrome | DirtyCursor);
    }
}

void CodeViewportItem::itemChange(ItemChange change, const ItemChangeData &value)
{
    QQuickItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        if (m_windowActiveConnection) {
            disconnect(m_windowActiveConnection);
        }
        ++m_sceneState.sceneGeneration;
        if (value.window) {
            m_windowActiveConnection = connect(value.window, &QQuickWindow::activeChanged, this, [this]() {
                syncBlinkTimer();
                scheduleRepaint(DirtyCursor);
            });
        }
        syncBlinkTimer();
        scheduleRepaint(DirtyRows | DirtyChrome | DirtyCursor);
    } else if (change == ItemDevicePixelRatioHasChanged || change == ItemVisibleHasChanged) {
        scheduleRepaint(DirtyRows | DirtyChrome | DirtyCursor);
    }
}

void CodeViewportItem::resetCursorBlink()
{
    m_cursorVisible = true;
    m_lastInputTimer.restart();
    syncBlinkTimer();
}

void CodeViewportItem::syncBlinkTimer()
{
    const bool shouldBlink = (m_mode == QLatin1String("editor")) && hasActiveFocus() && !m_reduceMotion && window()
        && window()->isActive() && m_controller && m_controller->hasDocument() && m_preeditText.isEmpty();
    if (shouldBlink) {
        if (!m_blinkTimer.isActive()) {
            m_blinkTimer.start();
        }
    } else {
        m_blinkTimer.stop();
        m_cursorVisible = true;
    }
}

void CodeViewportItem::focusInEvent(QFocusEvent *event)
{
    QQuickItem::focusInEvent(event);
    resetCursorBlink();
    scheduleRepaint(DirtyCursor);
}

bool CodeViewportItem::clearPreedit()
{
    const bool hadPreedit = !m_preeditText.isEmpty() || !m_preeditFormats.isEmpty();
    m_preeditText.clear();
    m_preeditFormats.clear();
    m_preeditCursorPos = 0;
    m_preeditCursorVisible = true;
    m_preeditCursorColor = {};
    return hadPreedit;
}

void CodeViewportItem::syncInputMethodState()
{
    const bool editable = (m_mode == QLatin1String("editor")) && m_controller && !m_controller->readOnly();
    setFlag(ItemAcceptsInputMethod, editable);
    if (hasActiveFocus()) {
        if (QInputMethod *im = QGuiApplication::inputMethod()) {
            im->update(Qt::ImEnabled);
        }
    }
}

void CodeViewportItem::focusOutEvent(QFocusEvent *event)
{
    QQuickItem::focusOutEvent(event);
    const bool hadPreedit = clearPreedit();
    resetPointerInteraction();
    syncBlinkTimer();
    scheduleRepaint(hadPreedit ? (DirtyRows | DirtyCursor) : DirtyCursor);
}

int CodeViewportItem::editorOffsetAtPoint(const QPointF &pos) const
{
    if (!m_controller || !m_controller->hasDocument()) {
        return 0;
    }
    const int lines = std::max(1, m_controller->lineCount());
    const int row = std::clamp(int(std::floor((pos.y() + m_contentY - topPadding()) / m_lineHeight)), 0, lines - 1);
    const qreal gutterW = gutterWidthForMode();
    const qreal localX = std::max<qreal>(0.0, pos.x() - gutterW - codeLeftPadding() + m_contentX);
    const QString text = m_controller->lineText(row + 1);
    int col = 0;
    if (int(text.size()) > kLongLineThreshold) {
        const int tab = effectiveTabWidth();
        bool resolvedFromBuilt = false;
        if (m_preparedValid && m_builtHasLongLine) {
            const LongLineSlice builtSlice =
                computeLongLineSlice(text, m_builtViewLeftX, m_builtViewRightX, tab, m_spaceAdvance);
            const auto entry = cachedLineSlice(row, 0, text, builtSlice.startChar, builtSlice.endChar);
            const qreal sliceWidth = entry->layout->lineCount() > 0 ? entry->layout->lineAt(0).naturalTextWidth() : 0.0;
            const bool inLeft = (builtSlice.startChar == 0) || (localX >= builtSlice.originX);
            const bool inRight =
                (builtSlice.endChar == int(text.size())) || (localX <= builtSlice.originX + sliceWidth);
            if (inLeft && inRight) {
                col = builtSlice.startChar
                    + (entry->layout->lineCount() > 0
                           ? entry->layout->lineAt(0).xToCursor(std::max<qreal>(0.0, localX - builtSlice.originX),
                                                                QTextLine::CursorBetweenCharacters)
                           : 0);
                resolvedFromBuilt = true;
            }
        }
        if (!resolvedFromBuilt) {
            const LongLineSlice slice = computeLongLineSlice(text, localX, localX, tab, m_spaceAdvance);
            const auto entry = cachedLineSlice(row, 0, text, slice.startChar, slice.endChar);
            if (entry->layout->lineCount() > 0) {
                col = slice.startChar
                    + entry->layout->lineAt(0).xToCursor(std::max<qreal>(0.0, localX - slice.originX),
                                                         QTextLine::CursorBetweenCharacters);
            } else {
                col = slice.startChar;
            }
        }
    } else {
        const auto layout = layoutForLine(row, 0, text);
        if (layout->lineCount() > 0) {
            col = layout->lineAt(0).xToCursor(localX, QTextLine::CursorBetweenCharacters);
        }
    }
    return m_controller->offsetForPosition(row + 1, col + 1);
}

CodeViewportItem::DiffHit CodeViewportItem::diffHitAtPoint(const QPointF &pos, int lockedSide) const
{
    DiffHit hit;
    const int rows = visualRowCount();
    if (rows <= 0) {
        return hit;
    }
    hit.row = std::clamp(int(std::floor((pos.y() + m_contentY - topPadding()) / m_lineHeight)), 0, rows - 1);
    const qreal gutterW = gutterWidthForMode();

    if (m_mode == QLatin1String("split")) {
        const qreal paneW = std::max<qreal>(1.0, std::floor((width() - 1.0) * 0.5));
        hit.side = (lockedSide == 0 || lockedSide == 1) ? lockedSide : (pos.x() >= paneW ? 1 : 0);
        const qreal paneOriginX = hit.side == 1 ? (paneW + 1.0) : 0.0;
        const qreal localX = std::max<qreal>(0.0, pos.x() - paneOriginX - gutterW - codeLeftPadding() + m_contentX);
        const QString text = hit.side == 1 ? m_splitRows.at(hit.row).newText : m_splitRows.at(hit.row).oldText;
        const auto layout = layoutForLine(hit.row, hit.side, text);
        if (layout->lineCount() > 0) {
            hit.col = layout->lineAt(0).xToCursor(localX, QTextLine::CursorBetweenCharacters);
        }
        return hit;
    }

    hit.side = 0;
    const qreal localX = std::max<qreal>(0.0, pos.x() - gutterW - codeLeftPadding() + m_contentX);
    const auto layout = layoutForLine(hit.row, 0, m_unifiedRows.at(hit.row).text);
    if (layout->lineCount() > 0) {
        hit.col = layout->lineAt(0).xToCursor(localX, QTextLine::CursorBetweenCharacters);
    }
    return hit;
}

bool CodeViewportItem::hasDiffSelection() const
{
    return m_diffAnchorRow >= 0 && m_diffCursorRow >= 0
        && (m_diffAnchorRow != m_diffCursorRow || m_diffAnchorCol != m_diffCursorCol);
}

void CodeViewportItem::clearDiffSelection()
{
    if (m_diffAnchorRow < 0 && m_diffCursorRow < 0) {
        return;
    }
    m_diffAnchorRow = -1;
    m_diffCursorRow = -1;
    m_diffAnchorCol = 0;
    m_diffCursorCol = 0;
    emit selectionChanged();
}

QString CodeViewportItem::selectedDiffText() const
{
    if (!hasDiffSelection()) {
        return {};
    }
    int r1 = m_diffAnchorRow;
    int c1 = m_diffAnchorCol;
    int r2 = m_diffCursorRow;
    int c2 = m_diffCursorCol;
    if (r1 > r2 || (r1 == r2 && c1 > c2)) {
        std::swap(r1, r2);
        std::swap(c1, c2);
    }
    const int rows = visualRowCount();
    r1 = std::clamp(r1, 0, rows - 1);
    r2 = std::clamp(r2, 0, rows - 1);

    const auto rowText = [this](int row) -> const QString & {
        if (m_mode == QLatin1String("split")) {
            return m_diffSelectionSide == 1 ? m_splitRows.at(row).newText : m_splitRows.at(row).oldText;
        }
        return m_unifiedRows.at(row).text;
    };

    if (r1 == r2) {
        const QString &line = rowText(r1);
        const int s = std::clamp(c1, 0, int(line.size()));
        const int e = std::clamp(c2, s, int(line.size()));
        return line.mid(s, e - s);
    }

    QString out;
    for (int r = r1; r <= r2; ++r) {
        if (r > r1) {
            out.append(QLatin1Char('\n'));
        }
        const QString &line = rowText(r);
        if (r == r1) {
            out.append(line.mid(std::clamp(c1, 0, int(line.size()))));
        } else if (r == r2) {
            out.append(line.left(std::clamp(c2, 0, int(line.size()))));
        } else {
            out.append(line);
        }
    }
    return out;
}

void CodeViewportItem::hoverMoveEvent(QHoverEvent *event)
{
    const QPointF pos = event->position();
    const qreal gutterW = gutterWidthForMode();
    if (m_mode == QLatin1String("editor")) {
        setCursor(pos.x() < gutterW ? Qt::ArrowCursor : Qt::IBeamCursor);
        return;
    }
    if (m_mode == QLatin1String("split")) {
        const qreal paneW = std::max<qreal>(1.0, std::floor((width() - 1.0) * 0.5));
        const qreal inPaneX = pos.x() >= paneW ? (pos.x() - paneW - 1.0) : pos.x();
        if (inPaneX < gutterW) {
            setCursor(m_interactiveLines ? Qt::PointingHandCursor : Qt::ArrowCursor);
        } else {
            setCursor(Qt::IBeamCursor);
        }
        return;
    }
    if (pos.x() < gutterW) {
        setCursor(m_interactiveLines ? Qt::PointingHandCursor : Qt::ArrowCursor);
    } else {
        setCursor(Qt::IBeamCursor);
    }
}

void CodeViewportItem::mousePressEvent(QMouseEvent *event)
{
    forceActiveFocus();
    const QPointF pos = event->position();

    if (event->button() == Qt::RightButton) {
        resetPointerInteraction();
        emit contextMenuRequested(pos.x(), pos.y());
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }

    if (m_mode == QLatin1String("editor")) {
        if (!m_controller || !m_controller->hasDocument()) {
            event->accept();
            return;
        }
        resetCursorBlink();
        m_pressPos = pos;
        m_lastDragPos = pos;
        const qreal gutterW = gutterWidthForMode();

        if (pos.x() < gutterW) {
            const int lines = std::max(1, m_controller->lineCount());
            const int targetLine =
                std::clamp(int(std::floor((pos.y() + m_contentY - topPadding()) / m_lineHeight)) + 1, 1, lines);
            m_clickCount = 0;
            m_multiClickTimer.invalidate();
            m_gutterDragging = true;
            m_gutterAnchorLine = targetLine;
            m_controller->selectLineAt(targetLine);
            event->accept();
            return;
        }

        const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
        const int offset = editorOffsetAtPoint(pos);
        if (shift) {
            m_clickCount = 1;
            m_multiClickTimer.invalidate();
            m_lastClickPos = pos;
            m_controller->setCursorOffset(offset, true);
            m_dragging = true;
            event->accept();
            return;
        }

        const int clickThresholdMs = QGuiApplication::styleHints()
            ? std::max(kMultiClickThresholdMs, QGuiApplication::styleHints()->mouseDoubleClickInterval())
            : kMultiClickThresholdMs;
        const bool consecutive = m_multiClickTimer.isValid() && m_multiClickTimer.elapsed() <= clickThresholdMs
            && (pos - m_lastClickPos).manhattanLength() <= 6.0;
        m_clickCount = consecutive ? (m_clickCount % 3) + 1 : 1;
        m_multiClickTimer.restart();
        m_lastClickPos = pos;

        if (m_clickCount == 2) {
            m_controller->selectWordAt(offset);
            m_dragging = false;
        } else if (m_clickCount == 3) {
            m_controller->selectLineAt(m_controller->lineForOffset(offset));
            m_dragging = false;
        } else {
            m_controller->setCursorOffset(offset, false);
            m_dragging = true;
        }
        event->accept();
        return;
    }

    m_pressPos = pos;
    m_diffPressActive = true;
    m_diffDragged = false;
    const DiffHit hit = diffHitAtPoint(pos);
    m_diffSelectionSide = hit.side;
    m_diffAnchorRow = hit.row;
    m_diffAnchorCol = hit.col;
    m_diffCursorRow = hit.row;
    m_diffCursorCol = hit.col;
    emit selectionChanged();
    scheduleRepaint(DirtyRows);
    event->accept();
}

void CodeViewportItem::mouseDoubleClickEvent(QMouseEvent *event)
{
    // Qt delivers MouseButtonPress followed by MouseButtonDblClick on the second
    // click; absorbing LeftButton here stops QQuickItem from re-invoking
    // mousePressEvent() and turning a double-click into a triple-click.
    if (event->button() == Qt::LeftButton) {
        event->accept();
        return;
    }
    QQuickItem::mouseDoubleClickEvent(event);
}

void CodeViewportItem::mouseMoveEvent(QMouseEvent *event)
{
    const QPointF pos = event->position();
    if (m_mode == QLatin1String("editor")) {
        if (!m_controller || !m_controller->hasDocument()) {
            return;
        }
        m_lastDragPos = pos;
        if (m_gutterDragging) {
            const int lines = std::max(1, m_controller->lineCount());
            const int curLine =
                std::clamp(int(std::floor((pos.y() + m_contentY - topPadding()) / m_lineHeight)) + 1, 1, lines);
            const int startLine = std::min(m_gutterAnchorLine, curLine);
            const int endLine = std::max(m_gutterAnchorLine, curLine);
            const int startOff = m_controller->offsetForLine(startLine);
            const int endOff =
                (endLine < lines) ? m_controller->offsetForLine(endLine + 1) : m_controller->totalLength();
            if (curLine >= m_gutterAnchorLine) {
                m_controller->setSelection(startOff, endOff);
            } else {
                m_controller->setSelection(endOff, startOff);
            }
            if (pos.y() < 0 || pos.y() > height()) {
                if (!m_autoScrollTimer.isActive()) m_autoScrollTimer.start();
            } else {
                m_autoScrollTimer.stop();
            }
            event->accept();
            return;
        }
        if (m_dragging) {
            const int offset = editorOffsetAtPoint(pos);
            m_controller->setCursorOffset(offset, true);
            const bool outside =
                pos.y() < 0 || pos.y() > height() || pos.x() < gutterWidthForMode() || pos.x() > width();
            if (outside) {
                if (!m_autoScrollTimer.isActive()) m_autoScrollTimer.start();
            } else {
                m_autoScrollTimer.stop();
            }
            event->accept();
        }
        return;
    }

    if (m_diffPressActive) {
        if (!m_diffDragged && (pos - m_pressPos).manhattanLength() >= kDragArmDistancePx) {
            m_diffDragged = true;
        }
        if (m_diffDragged) {
            const DiffHit hit = diffHitAtPoint(pos, m_mode == QLatin1String("split") ? m_diffSelectionSide : -1);
            m_diffCursorRow = hit.row;
            m_diffCursorCol = hit.col;
            emit selectionChanged();
            scheduleRepaint(DirtyRows);
        }
        event->accept();
    }
}

void CodeViewportItem::mouseReleaseEvent(QMouseEvent *event)
{
    m_dragging = false;
    m_gutterDragging = false;
    m_autoScrollTimer.stop();

    if (m_mode != QLatin1String("editor") && m_diffPressActive) {
        m_diffPressActive = false;
        if (!m_diffDragged) {
            clearDiffSelection();
            if (m_interactiveLines && !m_openPath.isEmpty() && visualRowCount() > 0) {
                const DiffHit hit = diffHitAtPoint(event->position());
                int line = 0;
                if (m_mode == QLatin1String("split") && hit.row < m_splitRows.size()) {
                    const SplitRow &row = m_splitRows.at(hit.row);
                    line = (hit.side == 1 && row.newLine > 0) ? row.newLine
                                                              : (row.newLine > 0 ? row.newLine : row.oldLine);
                } else if (hit.row < m_unifiedRows.size()) {
                    const UnifiedRow &row = m_unifiedRows.at(hit.row);
                    line = row.newLine > 0 ? row.newLine : row.oldLine;
                }
                if (line > 0) {
                    emit lineActivated(m_openPath, line, hit.col + 1);
                }
            }
            scheduleRepaint(DirtyRows);
        }
        m_diffDragged = false;
    }
    event->accept();
}

void CodeViewportItem::mouseUngrabEvent()
{
    resetPointerInteraction();
    QQuickItem::mouseUngrabEvent();
}

void CodeViewportItem::resetPointerInteraction()
{
    m_dragging = false;
    m_gutterDragging = false;
    m_diffPressActive = false;
    m_diffDragged = false;
    m_clickCount = 0;
    m_multiClickTimer.invalidate();
    m_autoScrollTimer.stop();
}

void CodeViewportItem::stepAutoScroll()
{
    if ((!m_dragging && !m_gutterDragging) || !m_controller) {
        m_autoScrollTimer.stop();
        return;
    }
    if (m_lastDragPos.y() < 0) {
        setContentY(m_contentY + std::max<qreal>(-m_lineHeight * 2.0, m_lastDragPos.y() * 0.4));
    } else if (m_lastDragPos.y() > height()) {
        setContentY(m_contentY + std::min<qreal>(m_lineHeight * 2.0, (m_lastDragPos.y() - height()) * 0.4));
    }
    const qreal gutterW = gutterWidthForMode();
    if (m_dragging) {
        if (m_lastDragPos.x() < gutterW) {
            setContentX(m_contentX - m_spaceAdvance * 3.0);
        } else if (m_lastDragPos.x() > width()) {
            setContentX(m_contentX + m_spaceAdvance * 3.0);
        }
        m_controller->setCursorOffset(editorOffsetAtPoint(m_lastDragPos), true);
    } else if (m_gutterDragging) {
        const int lines = std::max(1, m_controller->lineCount());
        const int curLine =
            std::clamp(int(std::floor((m_lastDragPos.y() + m_contentY - topPadding()) / m_lineHeight)) + 1, 1, lines);
        const int startLine = std::min(m_gutterAnchorLine, curLine);
        const int endLine = std::max(m_gutterAnchorLine, curLine);
        const int startOff = m_controller->offsetForLine(startLine);
        const int endOff = (endLine < lines) ? m_controller->offsetForLine(endLine + 1) : m_controller->totalLength();
        if (curLine >= m_gutterAnchorLine) {
            m_controller->setSelection(startOff, endOff);
        } else {
            m_controller->setSelection(endOff, startOff);
        }
    }
}

void CodeViewportItem::keyPressEvent(QKeyEvent *event)
{
    if (m_mode != QLatin1String("editor")) {
        if (event->matches(QKeySequence::Copy)) {
            copySelection();
            event->accept();
            return;
        }
        if (event->matches(QKeySequence::SelectAll)) {
            selectAll();
            event->accept();
            return;
        }
        event->ignore();
        return;
    }

    if (!m_controller || !m_controller->hasDocument()) {
        event->ignore();
        return;
    }

    resetCursorBlink();
    const Qt::KeyboardModifiers mods = event->modifiers();
    const bool shift = mods.testFlag(Qt::ShiftModifier);

    if (event->matches(QKeySequence::Undo)) {
        undo();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Redo)) {
        redo();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Cut)) {
        cut();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        pasteClipboard();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        selectAll();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::MoveToPreviousWord) || event->matches(QKeySequence::SelectPreviousWord)) {
        m_controller->moveCursorLeft(shift, true);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::MoveToNextWord) || event->matches(QKeySequence::SelectNextWord)) {
        m_controller->moveCursorRight(shift, true);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::MoveToStartOfDocument) || event->matches(QKeySequence::SelectStartOfDocument)) {
        m_controller->moveCursorDocumentStart(shift);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::MoveToEndOfDocument) || event->matches(QKeySequence::SelectEndOfDocument)) {
        m_controller->moveCursorDocumentEnd(shift);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::MoveToStartOfLine) || event->matches(QKeySequence::SelectStartOfLine)) {
        m_controller->moveCursorLineStart(shift, true);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::MoveToEndOfLine) || event->matches(QKeySequence::SelectEndOfLine)) {
        m_controller->moveCursorLineEnd(shift);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::DeleteStartOfWord)) {
        m_controller->deleteBackward(true);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::DeleteEndOfWord)) {
        m_controller->deleteForward(true);
        event->accept();
        return;
    }

    switch (event->key()) {
    case Qt::Key_Left:
        m_controller->moveCursorLeft(shift, false);
        event->accept();
        return;
    case Qt::Key_Right:
        m_controller->moveCursorRight(shift, false);
        event->accept();
        return;
    case Qt::Key_Up:
        m_controller->moveCursorVertical(-1, shift);
        event->accept();
        return;
    case Qt::Key_Down:
        m_controller->moveCursorVertical(1, shift);
        event->accept();
        return;
    case Qt::Key_Home:
        m_controller->moveCursorLineStart(shift, true);
        event->accept();
        return;
    case Qt::Key_End:
        m_controller->moveCursorLineEnd(shift);
        event->accept();
        return;
    case Qt::Key_PageUp: {
        const int pageLines = std::max(1, int(std::floor(height() / m_lineHeight)) - 1);
        m_controller->moveCursorVertical(-pageLines, shift);
        event->accept();
        return;
    }
    case Qt::Key_PageDown: {
        const int pageLines = std::max(1, int(std::floor(height() / m_lineHeight)) - 1);
        m_controller->moveCursorVertical(pageLines, shift);
        event->accept();
        return;
    }
    case Qt::Key_Return:
    case Qt::Key_Enter:
        m_controller->insertNewline();
        event->accept();
        return;
    case Qt::Key_Tab:
        m_controller->indent(false);
        event->accept();
        return;
    case Qt::Key_Backtab:
        m_controller->indent(true);
        event->accept();
        return;
    case Qt::Key_Backspace:
        m_controller->deleteBackward(false);
        event->accept();
        return;
    case Qt::Key_Delete:
        m_controller->deleteForward(false);
        event->accept();
        return;
    default: break;
    }

    const QString text = event->text();
    const bool hasCommandMod = mods.testFlag(Qt::ControlModifier) || mods.testFlag(Qt::MetaModifier);
    if (!hasCommandMod && !text.isEmpty() && !text.at(0).isNull() && text.at(0) >= QLatin1Char(' ')) {
        m_controller->insertText(text, true);
        event->accept();
        return;
    }

    event->ignore();
}

QVariant CodeViewportItem::inputMethodQuery(Qt::InputMethodQuery query) const
{
    const bool editable =
        (m_mode == QLatin1String("editor")) && m_controller && m_controller->hasDocument() && !m_controller->readOnly();
    switch (query) {
    case Qt::ImEnabled: return editable;
    case Qt::ImFont: return m_codeFont;
    case Qt::ImCursorRectangle: {
        if (!editable) {
            return QRectF(0, 0, kCaretWidth, m_lineHeight);
        }
        const int line = m_controller->cursorLine();
        const int col = m_controller->cursorColumn();
        const QString lineStr = m_controller->lineText(line);
        const int caretIndex = std::clamp(col - 1, 0, int(lineStr.size()));
        const qreal gutterW = gutterWidthForMode();
        const qreal currentViewLeftX = std::max<qreal>(0.0, m_contentX - codeLeftPadding());
        const qreal currentViewRightX = currentViewLeftX + std::max<qreal>(0.0, width() - gutterW);
        const bool useBuiltWindow = m_preparedValid && m_builtHasLongLine;
        const qreal viewLeftX = useBuiltWindow ? m_builtViewLeftX : currentViewLeftX;
        const qreal viewRightX = useBuiltWindow ? m_builtViewRightX : currentViewRightX;
        qreal localCaretX = 0.0;
        if (!m_preeditText.isEmpty()) {
            const int tab = effectiveTabWidth();
            LongLineSlice slice = {0, int(lineStr.size()), 0.0};
            if (int(lineStr.size()) > kLongLineThreshold) {
                slice = computeLongLineSlice(lineStr, viewLeftX, viewRightX, tab, m_spaceAdvance);
                if (caretIndex < slice.startChar || caretIndex > slice.endChar) {
                    const qreal approxX = visualXForChar(lineStr, caretIndex, tab, m_spaceAdvance);
                    slice = computeLongLineSlice(lineStr, approxX, approxX, tab, m_spaceAdvance);
                }
            }
            const int localInsert = std::clamp(caretIndex - slice.startChar, 0, slice.endChar - slice.startChar);
            QString composed = lineStr.mid(slice.startChar, slice.endChar - slice.startChar);
            composed.insert(localInsert, m_preeditText);
            const int composedCaret = localInsert + std::clamp(m_preeditCursorPos, 0, int(m_preeditText.size()));
            QTextLayout layout(composed, m_codeFont);
            QTextOption option;
            option.setWrapMode(QTextOption::NoWrap);
            option.setTabStopDistance(tab * m_spaceAdvance);
            layout.setTextOption(option);
            layout.beginLayout();
            layout.createLine();
            layout.endLayout();
            localCaretX = slice.originX + (layout.lineCount() > 0 ? layout.lineAt(0).cursorToX(composedCaret) : 0.0);
        } else {
            localCaretX = caretXForEditorLine(line - 1, lineStr, caretIndex, viewLeftX, viewRightX);
        }
        const qreal x = gutterW + codeLeftPadding() - m_contentX + localCaretX;
        const qreal y = topPadding() + (line - 1) * m_lineHeight - m_contentY;
        return QRectF(x, y, kCaretWidth, m_lineHeight);
    }
    case Qt::ImCursorPosition: return editable ? (m_controller->cursorColumn() - 1) : 0;
    case Qt::ImSurroundingText: return editable ? m_controller->lineText(m_controller->cursorLine()) : QString();
    case Qt::ImCurrentSelection: return editable ? m_controller->selectedText() : QString();
    default: return QQuickItem::inputMethodQuery(query);
    }
}

void CodeViewportItem::inputMethodEvent(QInputMethodEvent *event)
{
    if (m_mode != QLatin1String("editor") || !m_controller || m_controller->readOnly()) {
        event->ignore();
        return;
    }
    m_preeditText = event->preeditString();
    m_preeditFormats.clear();
    m_preeditCursorPos = int(m_preeditText.size());
    m_preeditCursorVisible = true;
    m_preeditCursorColor = {};
    if (!m_preeditText.isEmpty()) {
        for (const QInputMethodEvent::Attribute &attr : event->attributes()) {
            if (attr.type == QInputMethodEvent::Cursor) {
                m_preeditCursorPos = span::graphics::unicode::clampSurrogateBoundary(m_preeditText, attr.start);
                m_preeditCursorVisible = attr.length != 0;
                const QColor color = attr.value.value<QColor>();
                if (color.isValid()) m_preeditCursorColor = color;
            } else if (attr.type == QInputMethodEvent::TextFormat) {
                const int start = std::clamp(attr.start, 0, int(m_preeditText.size()));
                const int end = std::clamp(attr.start + std::max(0, attr.length), start, int(m_preeditText.size()));
                if (end > start) {
                    m_preeditFormats.push_back({start, end - start, charFormatFromVariant(attr.value)});
                }
            }
        }
    }
    const int replaceStart = event->replacementStart();
    const int replaceLength = event->replacementLength();
    if (replaceLength > 0) {
        const int base = m_controller->cursorOffset() + replaceStart;
        m_controller->setSelection(base, base + replaceLength);
    }
    if (!event->commitString().isEmpty()) {
        m_controller->insertText(event->commitString(), false);
    } else if (replaceLength > 0) {
        m_controller->deleteForward(false);
    }
    syncBlinkTimer();
    scheduleRepaint(DirtyRows | DirtyCursor);
    event->accept();
}

void CodeViewportItem::buildGutterChrome(CodeViewportLayerData &layer, qreal seamX, qreal height, qreal hairline,
                                         const std::shared_ptr<const GlyphAtlas> &atlas)
{
    layer.atlas = atlas;
    layer.batch.clear();
    if (m_contentX > 0.5 && atlas) {
        appendSolidRect(layer.batch, QRectF(seamX - hairline, 0.0, hairline, height), m_borderColor, *atlas);
        const bool dark = isDarkSurface(m_underlayColor);
        appendHorizontalGradient(layer.batch, QRectF(seamX, 0.0, kGutterShadowWidth, height),
                                 QColor(0, 0, 0, dark ? 76 : 22), QColor(0, 0, 0, 0), *atlas);
    }
    layer.revision = ++m_layerRevision;
}

void CodeViewportItem::updateEditorCursor(qreal dpr, qreal scrollY, qreal codeScrollX, int firstRow, int lastRow)
{
    CodeViewportPaneState &pane = m_sceneState.panes[0];
    pane.showCursor = false;
    pane.cursorRect = {};
    if (!m_controller || !m_controller->hasDocument() || !hasActiveFocus() || !m_cursorVisible) {
        return;
    }
    const int cursorLine = m_controller->cursorLine();
    const int row = cursorLine - 1;
    if (row < firstRow || row > lastRow) {
        return;
    }
    const bool hasPreedit = !m_preeditText.isEmpty();
    if (hasPreedit && !m_preeditCursorVisible) {
        return;
    }
    const int cursorCol = m_controller->cursorColumn();
    const QString lineStr = m_controller->lineText(cursorLine);
    const int caretBase = std::clamp(cursorCol - 1, 0, int(lineStr.size()));
    const qreal gutterW = gutterWidthForMode();
    const qreal currentViewLeftX = std::max<qreal>(0.0, m_contentX - codeLeftPadding());
    const qreal currentViewRightX = currentViewLeftX + std::max<qreal>(0.0, width() - gutterW);
    const bool useBuiltWindow = m_preparedValid && m_builtHasLongLine;
    const qreal viewLeftX = useBuiltWindow ? m_builtViewLeftX : currentViewLeftX;
    const qreal viewRightX = useBuiltWindow ? m_builtViewRightX : currentViewRightX;
    qreal localCaretX = 0.0;
    if (hasPreedit) {
        const int tab = effectiveTabWidth();
        LongLineSlice slice = {0, int(lineStr.size()), 0.0};
        if (int(lineStr.size()) > kLongLineThreshold) {
            slice = computeLongLineSlice(lineStr, viewLeftX, viewRightX, tab, m_spaceAdvance);
            if (caretBase < slice.startChar || caretBase > slice.endChar) {
                const qreal approxX = visualXForChar(lineStr, caretBase, tab, m_spaceAdvance);
                slice = computeLongLineSlice(lineStr, approxX, approxX, tab, m_spaceAdvance);
            }
        }
        const int localInsert = std::clamp(caretBase - slice.startChar, 0, slice.endChar - slice.startChar);
        QString composed = lineStr.mid(slice.startChar, slice.endChar - slice.startChar);
        composed.insert(localInsert, m_preeditText);
        QTextLayout layout(composed, m_codeFont);
        QTextOption option;
        option.setWrapMode(QTextOption::NoWrap);
        option.setTabStopDistance(tab * m_spaceAdvance);
        layout.setTextOption(option);
        layout.beginLayout();
        layout.createLine();
        layout.endLayout();
        if (layout.lineCount() <= 0) {
            return;
        }
        const int caretIndex = localInsert + std::clamp(m_preeditCursorPos, 0, int(m_preeditText.size()));
        localCaretX = slice.originX + layout.lineAt(0).cursorToX(caretIndex);
    } else {
        localCaretX = caretXForEditorLine(row, lineStr, caretBase, viewLeftX, viewRightX);
    }
    const qreal textTopOffset = snapToPixel((m_lineHeight - m_fontHeight) * 0.5, dpr);
    const qreal rowY = scrollY + snapToPixel((row - firstRow) * m_lineHeight, dpr);
    const qreal caretX = snapToPixel(codeScrollX + localCaretX, dpr);
    const qreal caretTop = snapToPixel(rowY + textTopOffset + 0.5, dpr);
    const qreal caretH = snapToPixel(std::max<qreal>(12.0, m_fontHeight - 1.0), dpr);
    const bool readOnly = m_controller->readOnly();
    pane.showCursor = true;
    pane.cursorRect = QRectF(caretX, caretTop, readOnly ? 1.5 : kCaretWidth, caretH);
    pane.cursorColor = hasPreedit && m_preeditCursorColor.isValid()
        ? m_preeditCursorColor
        : (readOnly ? withAlpha(m_gutterTextColor, 0.75) : m_cursorColor);
}

void CodeViewportItem::prepareEditorScene(qreal dpr, qreal hairline, bool rebuildRows, bool rebuildChrome,
                                          bool updateCursor)
{
    m_sceneState.showSplitDivider = false;
    m_sceneState.panes[1].active = false;
    CodeViewportPaneState &pane = m_sceneState.panes[0];

    if (!m_controller || !m_controller->hasDocument() || m_controller->lineCount() <= 0) {
        pane.active = false;
        m_builtHasLongLine = false;
        return;
    }

    const int totalLines = m_controller->lineCount();
    const qreal topPad = topPadding();
    const int firstRow = std::clamp(int(std::floor((m_contentY - topPad) / m_lineHeight)), 0, totalLines - 1);
    const int lastRow =
        std::clamp(int(std::ceil((m_contentY + height() - topPad) / m_lineHeight)), firstRow, totalLines - 1);

    const qreal gutterW = gutterWidthForMode();
    const qreal codeW = std::max<qreal>(0.0, width() - gutterW);
    const qreal scrollY = snapToPixel(topPad + firstRow * m_lineHeight - m_contentY, dpr);
    const qreal codeScrollX = snapToPixel(gutterW + codeLeftPadding() - m_contentX, dpr);
    const qreal textTopOffset = snapToPixel((m_lineHeight - m_fontHeight) * 0.5, dpr);
    const qreal viewLeftX = std::max<qreal>(0.0, m_contentX - codeLeftPadding());
    const qreal viewRightX = viewLeftX + codeW;

    pane.active = true;
    pane.codeClip = QRectF(gutterW, 0.0, codeW, height());
    pane.codeScrollX = codeScrollX;
    pane.codeScrollY = scrollY;
    pane.gutterClip = QRectF(0.0, 0.0, width(), height());
    pane.gutterBgRect = QRectF(0.0, 0.0, gutterW, height());
    pane.gutterScrollY = scrollY;

    if (rebuildRows) {
        const int visibleRows = lastRow - firstRow + 1;
        bool anyLongLine = false;
        const int cursorLine = m_controller->cursorLine();
        const bool hasSel = m_controller->hasSelection();

        const auto buildPass = [&]() {
            anyLongLine = false;
            const std::shared_ptr<const GlyphAtlas> atlas = m_glyphCache->atlas();
            pane.codeBackdrop.atlas = atlas;
            resetBatch(pane.codeBackdrop.batch, kQuadVertexCount, kQuadIndexCount);
            pane.codeContent.atlas = atlas;
            resetBatch(pane.codeContent.batch, qsizetype(visibleRows) * kVertsPerCodeRowEstimate,
                       qsizetype(visibleRows) * kIndicesPerCodeRowEstimate);
            pane.gutterContent.atlas = atlas;
            resetBatch(pane.gutterContent.batch, qsizetype(visibleRows) * kVertsPerGutterRowEstimate,
                       qsizetype(visibleRows) * kIndicesPerGutterRowEstimate);

            const int tab = effectiveTabWidth();
            const int cursorCol = m_controller->cursorColumn();
            const int selStart = std::min(m_controller->cursorOffset(), m_controller->selectionAnchor());
            const int selEnd = std::max(m_controller->cursorOffset(), m_controller->selectionAnchor());
            const int activeIndentCols = TextBuffer::leadingIndentColumns(m_controller->lineText(cursorLine), tab);
            const int activeGuideLevel = activeIndentCols / tab;

            const auto &matches = m_controller->searchMatches();
            const int currentMatchIdx = m_controller->currentMatchIndex() - 1;
            const int visibleStartOffset = m_controller->offsetForLine(firstRow + 1);
            const int visibleEndOffset =
                (lastRow + 1 < totalLines) ? m_controller->offsetForLine(lastRow + 2) : m_controller->totalLength();
            auto matchIt = std::lower_bound(matches.cbegin(), matches.cend(), visibleStartOffset,
                                            [](const QPair<int, int> &m, int off) { return m.second <= off; });

            const qreal gutterRightEdge = gutterW - kEditorGutterTrailingPad;
            const qreal gutterBaselineOffset = snapToPixel(textTopOffset + m_codeAscent, dpr);

            for (int row = firstRow; row <= lastRow; ++row) {
                const int ln = row + 1;
                const qreal localY = snapToPixel((row - firstRow) * m_lineHeight, dpr);
                const QString lineStr = m_controller->lineText(ln);
                const bool isCurrent = (ln == cursorLine);

                if (isCurrent && !hasSel) {
                    appendSolidRect(pane.codeBackdrop.batch, QRectF(gutterW, localY, codeW, m_lineHeight),
                                    m_currentLineColor, *atlas);
                    appendSolidRect(pane.gutterContent.batch, QRectF(0.0, localY, gutterW, m_lineHeight),
                                    m_currentLineColor, *atlas);
                }

                int indentCols = TextBuffer::leadingIndentColumns(lineStr, tab);
                if (isBlankLine(lineStr)) {
                    int prevCols = 0;
                    for (int p = row - 1; p >= std::max(0, row - kIndentLookaroundLines); --p) {
                        const QString prevStr = m_controller->lineText(p + 1);
                        if (!isBlankLine(prevStr)) {
                            prevCols = TextBuffer::leadingIndentColumns(prevStr, tab);
                            break;
                        }
                    }
                    int nextCols = 0;
                    for (int n = row + 1; n <= std::min(totalLines - 1, row + kIndentLookaroundLines); ++n) {
                        const QString nextStr = m_controller->lineText(n + 1);
                        if (!isBlankLine(nextStr)) {
                            nextCols = TextBuffer::leadingIndentColumns(nextStr, tab);
                            break;
                        }
                    }
                    indentCols = std::min(prevCols, nextCols);
                }
                appendIndentGuides(pane.codeContent.batch, localY, m_lineHeight, indentCols, tab, m_spaceAdvance,
                                   activeGuideLevel, std::abs(ln - cursorLine) <= 8, m_underlayColor, m_textColor,
                                   m_selectionColor, dpr, hairline, *atlas);

                const int lineStartOff = m_controller->offsetForLine(ln);
                const int lineEndOff = lineStartOff + int(lineStr.size());
                while (matchIt != matches.cend() && matchIt->second <= lineStartOff) {
                    ++matchIt;
                }
                const bool rowHasMatch =
                    (matchIt != matches.cend() && matchIt->first <= lineEndOff && matchIt->first <= visibleEndOffset);
                const bool rowHasSelection = hasSel && selEnd > lineStartOff && selStart <= lineEndOff;
                const bool hasPreeditHere = isCurrent && !m_preeditText.isEmpty();

                const bool isLongLine = int(lineStr.size()) > kLongLineThreshold;
                LongLineSlice slice = {0, int(lineStr.size()), 0.0};
                if (isLongLine) {
                    anyLongLine = true;
                    slice = computeLongLineSlice(lineStr, viewLeftX, viewRightX, tab, m_spaceAdvance);
                }

                std::shared_ptr<QTextLayout> layout;
                QTextLine textLine;
                QString layoutText;
                int preLocalInsert = 0;
                int preLen = 0;
                const bool preeditInSlice =
                    hasPreeditHere && (cursorCol - 1) >= slice.startChar && (cursorCol - 1) <= slice.endChar;

                if (hasPreeditHere || rowHasMatch || rowHasSelection) {
                    if (preeditInSlice) {
                        preLocalInsert =
                            std::clamp((cursorCol - 1) - slice.startChar, 0, slice.endChar - slice.startChar);
                        preLen = int(m_preeditText.size());
                        QString composed =
                            isLongLine ? lineStr.mid(slice.startChar, slice.endChar - slice.startChar) : lineStr;
                        composed.insert(preLocalInsert, m_preeditText);
                        layout = std::make_shared<QTextLayout>(composed, m_codeFont);
                        QTextOption option;
                        option.setWrapMode(QTextOption::NoWrap);
                        option.setTabStopDistance(tab * m_spaceAdvance);
                        layout->setTextOption(option);
                        layout->beginLayout();
                        layout->createLine();
                        layout->endLayout();
                        layoutText = layout->text();
                    } else {
                        const auto entry = cachedLineSlice(row, 0, lineStr, slice.startChar, slice.endChar);
                        layout = entry->layout;
                        layoutText = entry->text;
                    }
                    textLine = layout->lineCount() > 0 ? layout->lineAt(0) : QTextLine();
                }

                if (rowHasMatch && textLine.isValid()) {
                    for (auto it = matchIt; it != matches.cend() && it->first <= lineEndOff; ++it) {
                        if (it->second <= lineStartOff || it->first > visibleEndOffset) continue;
                        int sCol = std::clamp(it->first - lineStartOff, 0, int(lineStr.size()));
                        int eCol = std::clamp(it->second - lineStartOff, sCol, int(lineStr.size()));
                        if (eCol <= slice.startChar || sCol >= slice.endChar) continue;
                        sCol = std::max(sCol, slice.startChar) - slice.startChar;
                        eCol = std::min(eCol, slice.endChar) - slice.startChar;
                        if (preLen > 0) {
                            if (sCol >= preLocalInsert) sCol += preLen;
                            if (eCol > preLocalInsert) eCol += preLen;
                        }
                        if (eCol > sCol) {
                            const bool isCurMatch = int(std::distance(matches.cbegin(), it)) == currentMatchIdx;
                            const QColor &matchColor = isCurMatch ? m_searchCurrentColor : m_searchMatchColor;
                            for (const auto &[lo, hi] :
                                 span::graphics::unicode::visualSelectionSpans(textLine, layoutText, sCol, eCol)) {
                                appendRoundedRect(pane.codeContent.batch,
                                                  QRectF(slice.originX + lo, localY + 2.0,
                                                         std::max<qreal>(2.0, hi - lo), m_lineHeight - 4.0),
                                                  2.0, matchColor, *atlas);
                            }
                        }
                    }
                }

                if (rowHasSelection && textLine.isValid()) {
                    const int rawSCol = std::clamp(selStart - lineStartOff, 0, int(lineStr.size()));
                    const int rawECol = std::clamp(selEnd - lineStartOff, 0, int(lineStr.size()));
                    const bool overlapsSlice = (rawECol > slice.startChar && rawSCol < slice.endChar)
                        || (selEnd > lineEndOff && slice.endChar == int(lineStr.size()));
                    if (overlapsSlice) {
                        int sCol = std::clamp(rawSCol - slice.startChar, 0, slice.endChar - slice.startChar);
                        int eCol = std::clamp(rawECol - slice.startChar, sCol, slice.endChar - slice.startChar);
                        if (preLen > 0) {
                            if (sCol >= preLocalInsert) sCol += preLen;
                            if (eCol > preLocalInsert) eCol += preLen;
                            eCol = std::max(eCol, sCol);
                        }
                        auto spans = span::graphics::unicode::visualSelectionSpans(textLine, layoutText, sCol, eCol);
                        if (selEnd > lineEndOff && slice.endChar == int(lineStr.size())) {
                            if (spans.isEmpty()) {
                                const qreal edgeX = textLine.cursorToX(eCol);
                                spans.push_back({edgeX, edgeX + m_spaceAdvance * 0.65});
                            } else {
                                spans.back().second += m_spaceAdvance * 0.65;
                            }
                        }
                        for (const auto &[lo, hi] : spans) {
                            appendSolidRect(pane.codeContent.batch,
                                            QRectF(slice.originX + lo, localY, hi - lo, m_lineHeight), m_selectionColor,
                                            *atlas);
                        }
                    }
                }

                if (preeditInSlice && layout) {
                    const int preStart = preLocalInsert;
                    const int preEnd = preStart + preLen;
                    if (textLine.isValid()) {
                        for (const PreeditFormat &range : m_preeditFormats) {
                            if (range.format.background().style() == Qt::NoBrush) continue;
                            const QColor bg = range.format.background().color();
                            for (const auto &[lo, hi] : span::graphics::unicode::visualSelectionSpans(
                                     textLine, layoutText, preStart + range.start,
                                     preStart + range.start + range.length)) {
                                appendSolidRect(pane.codeContent.batch,
                                                QRectF(slice.originX + lo, localY, hi - lo, m_lineHeight), bg, *atlas);
                            }
                        }
                    }
                    appendTextLayout(pane.codeContent.batch, *layout, QPointF(slice.originX, localY + textTopOffset),
                                     m_textColor, *m_glyphCache);
                    if (textLine.isValid()) {
                        for (const auto &[lo, hi] :
                             span::graphics::unicode::visualSelectionSpans(textLine, layoutText, preStart, preEnd)) {
                            appendSolidRect(pane.codeContent.batch,
                                            QRectF(slice.originX + lo, localY + m_lineHeight - 2.0,
                                                   std::max<qreal>(2.0, hi - lo), 1.5),
                                            m_cursorColor, *m_glyphCache->atlas());
                        }
                    }
                } else if (slice.endChar > slice.startChar) {
                    const PreparedTextRow &prepared =
                        preparedCodeRow(row, 0, lineStr, m_textColor, textTopOffset, slice.startChar, slice.endChar);
                    appendBatchTranslated(pane.codeContent.batch, prepared.batch, float(slice.originX), float(localY));
                }

                const QString status = m_controller->gitStatusAt(ln);
                const bool added = status == QLatin1String("added");
                if (added || status == QLatin1String("modified")) {
                    const qreal nextLocalY = snapToPixel((row + 1 - firstRow) * m_lineHeight, dpr);
                    const qreal top = localY + (m_controller->gitStatusAt(ln - 1) == status ? 0.0 : kGitStripeEndInset);
                    const qreal bottom =
                        nextLocalY - (m_controller->gitStatusAt(ln + 1) == status ? 0.0 : kGitStripeEndInset);
                    appendSolidRect(pane.gutterContent.batch, QRectF(0.0, top, kGitStripeWidth, bottom - top),
                                    added ? m_gitAddedColor : m_gitModifiedColor, *atlas);
                }
                if (m_controller->deletionBeforeAt(ln)) {
                    appendTriangle(pane.gutterContent.batch, QPointF(0.0, localY - 2.5), QPointF(6.0, localY),
                                   QPointF(0.0, localY + 2.5), m_gitDeletedColor, *atlas);
                }

                appendGutterNumber(pane.gutterContent.batch, ln, isCurrent,
                                   isCurrent ? m_gutterActiveTextColor : m_gutterTextColor, gutterRightEdge,
                                   localY + gutterBaselineOffset, dpr);
            }
        };

        const std::shared_ptr<const GlyphAtlas> initialAtlas = m_glyphCache->atlas();
        for (int attempt = 0; attempt < kMaxAtlasRolloverRetries; ++attempt) {
            const std::shared_ptr<const GlyphAtlas> startAtlas = m_glyphCache->atlas();
            buildPass();
            if (m_glyphCache->atlas() == startAtlas) {
                break;
            }
        }
        if (m_glyphCache->atlas() != initialAtlas) {
            rebuildChrome = true;
        }
        m_builtCursorLine = cursorLine;
        m_builtHasSelection = hasSel;
        m_builtHasLongLine = anyLongLine;
        m_builtViewLeftX = viewLeftX;
        m_builtViewRightX = viewRightX;
        pane.codeBackdrop.revision = ++m_layerRevision;
        pane.codeContent.revision = ++m_layerRevision;
        pane.gutterContent.revision = ++m_layerRevision;
    }

    if (rebuildChrome || pane.gutterChrome.atlas != m_glyphCache->atlas()) {
        buildGutterChrome(pane.gutterChrome, gutterW, height(), hairline, m_glyphCache->atlas());
    }

    if (updateCursor) {
        updateEditorCursor(dpr, scrollY, codeScrollX, firstRow, lastRow);
    }
}

void CodeViewportItem::prepareUnifiedDiffScene(qreal dpr, qreal hairline, bool rebuildRows, bool rebuildChrome)
{
    m_sceneState.showSplitDivider = false;
    m_sceneState.panes[1].active = false;
    CodeViewportPaneState &pane = m_sceneState.panes[0];

    const int totalRows = int(m_unifiedRows.size());
    if (totalRows <= 0) {
        pane.active = false;
        return;
    }

    const qreal topPad = topPadding();
    const int firstRow = std::clamp(int(std::floor((m_contentY - topPad) / m_lineHeight)), 0, totalRows - 1);
    const int lastRow =
        std::clamp(int(std::ceil((m_contentY + height() - topPad) / m_lineHeight)), firstRow, totalRows - 1);

    const qreal gutterW = gutterWidthForMode();
    const qreal codeW = std::max<qreal>(0.0, width() - gutterW);
    const qreal scrollY = snapToPixel(topPad + firstRow * m_lineHeight - m_contentY, dpr);
    const qreal codeScrollX = snapToPixel(gutterW + codeLeftPadding() - m_contentX, dpr);
    const qreal textTopOffset = snapToPixel((m_lineHeight - m_fontHeight) * 0.5, dpr);

    pane.active = true;
    pane.showCursor = false;
    pane.codeClip = QRectF(gutterW, 0.0, codeW, height());
    pane.codeScrollX = codeScrollX;
    pane.codeScrollY = scrollY;
    pane.gutterClip = QRectF(0.0, 0.0, width(), height());
    pane.gutterBgRect = QRectF(0.0, 0.0, gutterW, height());
    pane.gutterScrollY = scrollY;

    if (rebuildRows) {
        const int visibleRows = lastRow - firstRow + 1;
        const auto buildPass = [&]() {
            const std::shared_ptr<const GlyphAtlas> atlas = m_glyphCache->atlas();
            pane.codeBackdrop.atlas = atlas;
            resetBatch(pane.codeBackdrop.batch, qsizetype(visibleRows) * kQuadVertexCount,
                       qsizetype(visibleRows) * kQuadIndexCount);
            pane.codeContent.atlas = atlas;
            resetBatch(pane.codeContent.batch, qsizetype(visibleRows) * kVertsPerCodeRowEstimate,
                       qsizetype(visibleRows) * kIndicesPerCodeRowEstimate);
            pane.gutterContent.atlas = atlas;
            resetBatch(pane.gutterContent.batch, qsizetype(visibleRows) * kVertsPerGutterRowEstimate * 2,
                       qsizetype(visibleRows) * kIndicesPerGutterRowEstimate * 2);

            const int tab = effectiveTabWidth();
            const qreal singleColW = (gutterW - kGitStripeWidth - 2.0) * 0.5;
            const qreal oldColRight = kGitStripeWidth + singleColW - 4.0;
            const qreal newColRight = kGitStripeWidth + singleColW * 2.0 - 6.0;
            const qreal gutterBaselineOffset = snapToPixel(textTopOffset + m_codeAscent, dpr);

            int selR1 = m_diffAnchorRow, selC1 = m_diffAnchorCol, selR2 = m_diffCursorRow, selC2 = m_diffCursorCol;
            const bool hasSel = hasDiffSelection();
            if (hasSel && (selR1 > selR2 || (selR1 == selR2 && selC1 > selC2))) {
                std::swap(selR1, selR2);
                std::swap(selC1, selC2);
            }

            for (int row = firstRow; row <= lastRow; ++row) {
                const UnifiedRow &item = m_unifiedRows.at(row);
                const qreal localY = snapToPixel((row - firstRow) * m_lineHeight, dpr);

                if (item.kind == QLatin1String("add")) {
                    appendSolidRect(pane.codeBackdrop.batch, QRectF(gutterW, localY, codeW, m_lineHeight),
                                    m_diffAddTintColor, *atlas);
                    appendSolidRect(pane.gutterContent.batch, QRectF(0.0, localY, gutterW, m_lineHeight),
                                    m_diffAddTintColor, *atlas);
                    appendSolidRect(pane.gutterContent.batch, QRectF(0.0, localY, kGitStripeWidth, m_lineHeight),
                                    m_gitAddedColor, *atlas);
                } else if (item.kind == QLatin1String("delete")) {
                    appendSolidRect(pane.codeBackdrop.batch, QRectF(gutterW, localY, codeW, m_lineHeight),
                                    m_diffDeleteTintColor, *atlas);
                    appendSolidRect(pane.gutterContent.batch, QRectF(0.0, localY, gutterW, m_lineHeight),
                                    m_diffDeleteTintColor, *atlas);
                    appendSolidRect(pane.gutterContent.batch, QRectF(0.0, localY, kGitStripeWidth, m_lineHeight),
                                    m_gitDeletedColor, *atlas);
                }

                appendIndentGuides(pane.codeContent.batch, localY, m_lineHeight,
                                   TextBuffer::leadingIndentColumns(item.text, tab), tab, m_spaceAdvance, 0, false,
                                   m_underlayColor, m_textColor, m_selectionColor, dpr, hairline, *atlas);

                if (hasSel && row >= selR1 && row <= selR2) {
                    const auto lineEntry = cachedLine(row, 0, item.text);
                    if (lineEntry->layout->lineCount() > 0) {
                        const QTextLine tl = lineEntry->layout->lineAt(0);
                        const int s = (row == selR1) ? std::clamp(selC1, 0, int(item.text.size())) : 0;
                        const int e =
                            (row == selR2) ? std::clamp(selC2, 0, int(item.text.size())) : int(item.text.size());
                        auto spans = span::graphics::unicode::visualSelectionSpans(tl, item.text, s, e);
                        if (row < selR2) {
                            if (spans.isEmpty()) {
                                const qreal edgeX = tl.cursorToX(e);
                                spans.push_back({edgeX, edgeX + m_spaceAdvance * 0.65});
                            } else {
                                spans.back().second += m_spaceAdvance * 0.65;
                            }
                        }
                        for (const auto &[lo, hi] : spans) {
                            appendSolidRect(pane.codeContent.batch, QRectF(lo, localY, hi - lo, m_lineHeight),
                                            m_selectionColor, *atlas);
                        }
                    }
                }

                const QColor linePen = item.kind == QLatin1String("add") ? m_gitAddedColor
                    : item.kind == QLatin1String("delete")               ? m_gitDeletedColor
                                                                         : m_textColor;
                const PreparedTextRow &prepared = preparedCodeRow(row, 0, item.text, linePen, textTopOffset);
                appendBatchTranslated(pane.codeContent.batch, prepared.batch, 0.0f, float(localY));

                if (item.oldLine > 0) {
                    const QColor color = item.kind == QLatin1String("delete") ? m_gitDeletedColor : m_gutterTextColor;
                    appendGutterNumber(pane.gutterContent.batch, item.oldLine, false, color, oldColRight,
                                       localY + gutterBaselineOffset, dpr);
                }
                if (item.newLine > 0) {
                    const QColor color = item.kind == QLatin1String("add") ? m_gitAddedColor : m_gutterTextColor;
                    appendGutterNumber(pane.gutterContent.batch, item.newLine, false, color, newColRight,
                                       localY + gutterBaselineOffset, dpr);
                }
            }
        };

        const std::shared_ptr<const GlyphAtlas> initialAtlas = m_glyphCache->atlas();
        for (int attempt = 0; attempt < kMaxAtlasRolloverRetries; ++attempt) {
            const std::shared_ptr<const GlyphAtlas> startAtlas = m_glyphCache->atlas();
            buildPass();
            if (m_glyphCache->atlas() == startAtlas) {
                break;
            }
        }
        if (m_glyphCache->atlas() != initialAtlas) {
            rebuildChrome = true;
        }
        m_builtHasLongLine = false;
        pane.codeBackdrop.revision = ++m_layerRevision;
        pane.codeContent.revision = ++m_layerRevision;
        pane.gutterContent.revision = ++m_layerRevision;
    }

    if (rebuildChrome || pane.gutterChrome.atlas != m_glyphCache->atlas()) {
        buildGutterChrome(pane.gutterChrome, gutterW, height(), hairline, m_glyphCache->atlas());
    }
}

void CodeViewportItem::prepareSplitDiffScene(qreal dpr, qreal hairline, bool rebuildRows, bool rebuildChrome)
{
    const int totalRows = int(m_splitRows.size());
    if (totalRows <= 0) {
        m_sceneState.panes[0].active = false;
        m_sceneState.panes[1].active = false;
        m_sceneState.showSplitDivider = false;
        return;
    }

    const qreal topPad = topPadding();
    const int firstRow = std::clamp(int(std::floor((m_contentY - topPad) / m_lineHeight)), 0, totalRows - 1);
    const int lastRow =
        std::clamp(int(std::ceil((m_contentY + height() - topPad) / m_lineHeight)), firstRow, totalRows - 1);

    const qreal paneW = std::max<qreal>(1.0, std::floor((width() - hairline) * 0.5));
    const qreal rightPaneX = paneW + hairline;
    const qreal rightPaneW = std::max<qreal>(0.0, width() - rightPaneX);
    const qreal gutterW = gutterWidthForMode();
    const qreal scrollY = snapToPixel(topPad + firstRow * m_lineHeight - m_contentY, dpr);
    const qreal textTopOffset = snapToPixel((m_lineHeight - m_fontHeight) * 0.5, dpr);

    m_sceneState.showSplitDivider = true;
    m_sceneState.splitDividerRect = QRectF(paneW, 0.0, hairline, height());
    m_sceneState.splitDividerColor = m_borderColor;

    const qreal origins[2] = {0.0, rightPaneX};
    const qreal widths[2] = {paneW, rightPaneW};
    for (int side = 0; side < 2; ++side) {
        CodeViewportPaneState &pane = m_sceneState.panes[side];
        const qreal codeX = origins[side] + gutterW;
        const qreal codeW = std::max<qreal>(0.0, widths[side] - gutterW);
        pane.active = true;
        pane.showCursor = false;
        pane.codeClip = QRectF(codeX, 0.0, codeW, height());
        pane.codeScrollX = snapToPixel(codeX + codeLeftPadding() - m_contentX, dpr);
        pane.codeScrollY = scrollY;
        pane.gutterClip = QRectF(origins[side], 0.0, widths[side], height());
        pane.gutterBgRect = QRectF(origins[side], 0.0, gutterW, height());
        pane.gutterScrollY = scrollY;
    }

    if (rebuildRows) {
        const int visibleRows = lastRow - firstRow + 1;
        const auto buildPass = [&]() {
            const std::shared_ptr<const GlyphAtlas> atlas = m_glyphCache->atlas();
            const int tab = effectiveTabWidth();
            const qreal gutterBaselineOffset = snapToPixel(textTopOffset + m_codeAscent, dpr);

            int selR1 = m_diffAnchorRow, selC1 = m_diffAnchorCol, selR2 = m_diffCursorRow, selC2 = m_diffCursorCol;
            const bool hasSel = hasDiffSelection();
            if (hasSel && (selR1 > selR2 || (selR1 == selR2 && selC1 > selC2))) {
                std::swap(selR1, selR2);
                std::swap(selC1, selC2);
            }

            for (int side = 0; side < 2; ++side) {
                CodeViewportPaneState &pane = m_sceneState.panes[side];
                pane.codeBackdrop.atlas = atlas;
                resetBatch(pane.codeBackdrop.batch, qsizetype(visibleRows) * 4, qsizetype(visibleRows) * 6);
                pane.codeContent.atlas = atlas;
                resetBatch(pane.codeContent.batch, qsizetype(visibleRows) * kVertsPerCodeRowEstimate,
                           qsizetype(visibleRows) * kIndicesPerCodeRowEstimate);
                pane.gutterContent.atlas = atlas;
                resetBatch(pane.gutterContent.batch, qsizetype(visibleRows) * kVertsPerGutterRowEstimate,
                           qsizetype(visibleRows) * kIndicesPerGutterRowEstimate);

                const qreal originX = origins[side];
                const qreal codeX = originX + gutterW;
                const qreal codeW = std::max<qreal>(0.0, widths[side] - gutterW);
                const qreal rightEdge = originX + gutterW - 8.0;

                for (int row = firstRow; row <= lastRow; ++row) {
                    const SplitRow &item = m_splitRows.at(row);
                    const qreal localY = snapToPixel((row - firstRow) * m_lineHeight, dpr);
                    const bool changed = (side == 0) ? item.oldChanged : item.newChanged;
                    const QString &text = (side == 0) ? item.oldText : item.newText;
                    const int lineNum = (side == 0) ? item.oldLine : item.newLine;

                    if (changed) {
                        const QColor &tint = side == 0 ? m_diffDeleteTintColor : m_diffAddTintColor;
                        const QColor &stripe = side == 0 ? m_gitDeletedColor : m_gitAddedColor;
                        appendSolidRect(pane.codeBackdrop.batch, QRectF(codeX, localY, codeW, m_lineHeight), tint,
                                        *atlas);
                        appendSolidRect(pane.gutterContent.batch, QRectF(originX, localY, gutterW, m_lineHeight), tint,
                                        *atlas);
                        appendSolidRect(pane.gutterContent.batch,
                                        QRectF(originX, localY, kGitStripeWidth, m_lineHeight), stripe, *atlas);
                    }

                    appendIndentGuides(pane.codeContent.batch, localY, m_lineHeight,
                                       TextBuffer::leadingIndentColumns(text, tab), tab, m_spaceAdvance, 0, false,
                                       m_underlayColor, m_textColor, m_selectionColor, dpr, hairline, *atlas);

                    if (hasSel && m_diffSelectionSide == side && row >= selR1 && row <= selR2) {
                        const auto lineEntry = cachedLine(row, side, text);
                        if (lineEntry->layout->lineCount() > 0) {
                            const QTextLine tl = lineEntry->layout->lineAt(0);
                            const int s = (row == selR1) ? std::clamp(selC1, 0, int(text.size())) : 0;
                            const int e = (row == selR2) ? std::clamp(selC2, 0, int(text.size())) : int(text.size());
                            auto spans = span::graphics::unicode::visualSelectionSpans(tl, text, s, e);
                            if (row < selR2) {
                                if (spans.isEmpty()) {
                                    const qreal edgeX = tl.cursorToX(e);
                                    spans.push_back({edgeX, edgeX + m_spaceAdvance * 0.65});
                                } else {
                                    spans.back().second += m_spaceAdvance * 0.65;
                                }
                            }
                            for (const auto &[lo, hi] : spans) {
                                appendSolidRect(pane.codeContent.batch, QRectF(lo, localY, hi - lo, m_lineHeight),
                                                m_selectionColor, *atlas);
                            }
                        }
                    }

                    const QColor linePen = changed ? (side == 0 ? m_gitDeletedColor : m_gitAddedColor) : m_textColor;
                    const PreparedTextRow &prepared = preparedCodeRow(row, side, text, linePen, textTopOffset);
                    appendBatchTranslated(pane.codeContent.batch, prepared.batch, 0.0f, float(localY));

                    if (lineNum > 0) {
                        const QColor numColor =
                            changed ? (side == 0 ? m_gitDeletedColor : m_gitAddedColor) : m_gutterTextColor;
                        appendGutterNumber(pane.gutterContent.batch, lineNum, false, numColor, rightEdge,
                                           localY + gutterBaselineOffset, dpr);
                    }
                }
            }
        };

        const std::shared_ptr<const GlyphAtlas> initialAtlas = m_glyphCache->atlas();
        for (int attempt = 0; attempt < kMaxAtlasRolloverRetries; ++attempt) {
            const std::shared_ptr<const GlyphAtlas> startAtlas = m_glyphCache->atlas();
            buildPass();
            if (m_glyphCache->atlas() == startAtlas) {
                break;
            }
        }
        if (m_glyphCache->atlas() != initialAtlas) {
            rebuildChrome = true;
        }
        m_builtHasLongLine = false;
        for (int side = 0; side < 2; ++side) {
            m_sceneState.panes[side].codeBackdrop.revision = ++m_layerRevision;
            m_sceneState.panes[side].codeContent.revision = ++m_layerRevision;
            m_sceneState.panes[side].gutterContent.revision = ++m_layerRevision;
        }
    }

    const std::shared_ptr<const GlyphAtlas> currentAtlas = m_glyphCache->atlas();
    if (rebuildChrome || m_sceneState.panes[0].gutterChrome.atlas != currentAtlas
        || m_sceneState.panes[1].gutterChrome.atlas != currentAtlas) {
        buildGutterChrome(m_sceneState.panes[0].gutterChrome, gutterW, height(), hairline, currentAtlas);
        buildGutterChrome(m_sceneState.panes[1].gutterChrome, rightPaneX + gutterW, height(), hairline, currentAtlas);
    }
}

void CodeViewportItem::updatePolish()
{
    const qreal dpr = window() ? std::max<qreal>(1.0, window()->effectiveDevicePixelRatio()) : 1.0;
    const qreal hairline = 1.0 / dpr;

    if (!m_glyphCache || !nearlyEqual(m_preparedDpr, dpr)) {
        m_glyphCache = GlyphRunCache::acquire(dpr);
        m_preparedDpr = dpr;
        m_dirty |= DirtyCache | DirtyRows | DirtyChrome | DirtyCursor;
    }

    if (m_dirty & DirtyCache) {
        invalidateLayoutCache();
    }

    m_sceneState.itemWidth = width();
    m_sceneState.itemHeight = height();
    m_sceneState.devicePixelRatio = dpr;
    m_sceneState.underlayColor = m_underlayColor;

    const int rows = visualRowCount();
    if (width() <= 0.0 || height() <= 0.0 || rows <= 0) {
        m_sceneState.panes[0].active = false;
        m_sceneState.panes[1].active = false;
        m_sceneState.showSplitDivider = false;
        m_builtFirstRow = -1;
        m_builtLastRow = -1;
        m_builtCursorLine = -1;
        m_builtHasSelection = false;
        m_builtHasLongLine = false;
        m_builtGutterShadow = false;
        m_preparedValid = true;
        m_dirty = DirtyNone;
        update();
        return;
    }

    const qreal topPad = topPadding();
    const int firstRow = std::clamp(int(std::floor((m_contentY - topPad) / m_lineHeight)), 0, rows - 1);
    const int lastRow = std::clamp(int(std::ceil((m_contentY + height() - topPad) / m_lineHeight)), firstRow, rows - 1);
    const bool hasShadow = m_contentX > 0.5;
    const qreal viewLeftX = std::max<qreal>(0.0, m_contentX - codeLeftPadding());
    const qreal viewRightX = viewLeftX + std::max<qreal>(0.0, width() - gutterWidthForMode());
    const qreal refetchMargin = kLongLineWindowMarginChars * m_spaceAdvance * kLongLineRefetchMarginFactor;
    const bool longLineWindowMoved = m_preparedValid && m_builtHasLongLine && m_mode == QLatin1String("editor")
        && (viewLeftX < m_builtViewLeftX - refetchMargin || viewRightX > m_builtViewRightX + refetchMargin);
    const bool rowsRangeChanged = !m_preparedValid || firstRow != m_builtFirstRow || lastRow != m_builtLastRow;
    const bool shadowChanged = !m_preparedValid || hasShadow != m_builtGutterShadow;
    const bool rebuildRows = rowsRangeChanged || longLineWindowMoved || (m_dirty & DirtyRows) != 0;
    const bool rebuildChrome = shadowChanged || (m_dirty & DirtyChrome) != 0;
    const bool updateCursor = rebuildRows || (m_dirty & (DirtyCursor | DirtyScroll | DirtyChrome)) != 0;

    if (m_mode == QLatin1String("editor")) {
        prepareEditorScene(dpr, hairline, rebuildRows, rebuildChrome, updateCursor);
    } else if (m_mode == QLatin1String("split")) {
        prepareSplitDiffScene(dpr, hairline, rebuildRows, rebuildChrome);
    } else {
        prepareUnifiedDiffScene(dpr, hairline, rebuildRows, rebuildChrome);
    }

    m_builtFirstRow = firstRow;
    m_builtLastRow = lastRow;
    m_builtGutterShadow = hasShadow;
    m_preparedValid = true;
    m_dirty = DirtyNone;
    update();
}

QSGNode *CodeViewportItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    return CodeViewportSceneGraph::sync(oldNode, m_sceneState, window());
}
