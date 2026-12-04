#include "documents/code_viewport_item.h"

#include <QClipboard>
#include <QCursor>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QHoverEvent>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QQuickWindow>
#include <QRawFont>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kMaxLayoutCacheEntries = 256;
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

void buildOutlines(const QTextLayout &layout, QPainterPath &outline, QVector<QGlyphRun> &bitmapRuns)
{
    outline = QPainterPath();
    outline.setFillRule(Qt::WindingFill);
    bitmapRuns.clear();
    for (const QGlyphRun &run : layout.glyphRuns()) {
        const QRawFont raw = run.rawFont();
        const QList<quint32> glyphs = run.glyphIndexes();
        const QList<QPointF> positions = run.positions();
        QList<quint32> fallbackGlyphs;
        QList<QPointF> fallbackPositions;
        for (qsizetype i = 0; i < glyphs.size(); ++i) {
            QPainterPath gp = raw.pathForGlyph(glyphs.at(i));
            if (gp.isEmpty()) {
                if (!raw.boundingRect(glyphs.at(i)).isEmpty()) {
                    fallbackGlyphs.push_back(glyphs.at(i));
                    fallbackPositions.push_back(positions.at(i));
                }
                continue;
            }
            gp.translate(positions.at(i));
            outline.addPath(gp);
        }
        if (!fallbackGlyphs.isEmpty()) {
            QGlyphRun fallback;
            fallback.setRawFont(raw);
            fallback.setGlyphIndexes(fallbackGlyphs);
            fallback.setPositions(fallbackPositions);
            bitmapRuns.push_back(std::move(fallback));
        }
    }
}

void drawOutlines(QPainter *painter, const QPainterPath &outline, const QVector<QGlyphRun> &bitmapRuns,
                  const QPointF &pos, const QColor &color)
{
    if (!outline.isEmpty()) {
        painter->save();
        painter->translate(pos);
        painter->fillPath(outline, color);
        painter->restore();
    }
    if (!bitmapRuns.isEmpty()) {
        painter->setPen(color);
        for (const QGlyphRun &run : bitmapRuns) {
            painter->drawGlyphRun(pos, run);
        }
    }
}

void drawLayoutText(QPainter *painter, const QTextLayout &layout, const QPointF &pos, const QColor &color, qreal dpr)
{
    if (dpr <= 1.0) {
        painter->setPen(color);
        layout.draw(painter, pos);
        return;
    }
    QPainterPath outline;
    QVector<QGlyphRun> bitmapRuns;
    buildOutlines(layout, outline, bitmapRuns);
    drawOutlines(painter, outline, bitmapRuns, pos, color);
}

void drawGutterNumber(QPainter *painter, const QFont &font, const QPointF &baselinePos, const QString &text,
                      const QColor &color, qreal dpr)
{
    if (dpr <= 1.0) {
        painter->setFont(font);
        painter->setPen(color);
        painter->drawText(baselinePos, text);
        return;
    }
    QTextLayout layout(text, font);
    layout.beginLayout();
    const QTextLine line = layout.createLine();
    layout.endLayout();
    if (!line.isValid()) {
        return;
    }
    drawLayoutText(painter, layout, QPointF(baselinePos.x(), baselinePos.y() - line.ascent()), color, dpr);
}

}

struct CodeViewportItem::CachedLine {
    std::shared_ptr<QTextLayout> layout;
    QPainterPath outline;
    QVector<QGlyphRun> bitmapRuns;
    bool outlinesBuilt = false;
};

CodeViewportItem::CodeViewportItem(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    setOpaquePainting(true);
    setAntialiasing(true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
    setAcceptHoverEvents(true);
    setFlag(ItemAcceptsInputMethod, true);

    m_blinkTimer.setInterval(kCursorBlinkIntervalMs);
    connect(&m_blinkTimer, &QTimer::timeout, this, [this]() {
        if (m_lastInputTimer.isValid() && m_lastInputTimer.elapsed() >= kCursorBlinkHoldMs) {
            m_blinkTimer.stop();
            if (!m_cursorVisible) {
                m_cursorVisible = true;
                update();
            }
            return;
        }
        m_cursorVisible = !m_cursorVisible;
        update();
    });

    m_autoScrollTimer.setInterval(kAutoScrollIntervalMs);
    connect(&m_autoScrollTimer, &QTimer::timeout, this, &CodeViewportItem::stepAutoScroll);

    m_lastInputTimer.start();
    updateMetrics();
}

CodeViewportItem::~CodeViewportItem() = default;

void CodeViewportItem::setMode(const QString &mode)
{
    if (m_mode == mode) {
        return;
    }
    m_mode = mode;
    clearDiffSelection();
    invalidateLayoutCache();
    rebuildDiffRows();
    recomputeContentBounds();
    syncBlinkTimer();
    emit modeChanged();
    update();
}

void CodeViewportItem::setController(EditorController *controller)
{
    if (m_controller == controller) {
        return;
    }
    if (m_controller) {
        disconnect(m_controller, nullptr, this, nullptr);
    }
    m_controller = controller;
    if (m_controller) {
        connect(m_controller, &EditorController::documentMetricsChanged, this, [this]() {
            invalidateLayoutCache();
            recomputeContentBounds();
            update();
        });
        connect(m_controller, &EditorController::tabWidthChanged, this, [this]() {
            invalidateLayoutCache();
            recomputeContentBounds();
            update();
        });
        connect(m_controller, &EditorController::repaintRequested, this, [this]() {
            invalidateLayoutCache();
            resetCursorBlink();
            update();
        });
        connect(m_controller, &EditorController::cursorInfoChanged, this, [this]() {
            emit selectionChanged();
            update();
        });
        connect(m_controller, &EditorController::readOnlyChanged, this, [this]() {
            setFlag(ItemAcceptsInputMethod, m_mode == QLatin1String("editor") && !m_controller->readOnly());
            syncBlinkTimer();
            update();
        });
        connect(m_controller, &EditorController::scrollToCursorRequested, this, &CodeViewportItem::ensureCursorVisible);
        setFlag(ItemAcceptsInputMethod, m_mode == QLatin1String("editor") && !m_controller->readOnly());
    }
    invalidateLayoutCache();
    recomputeContentBounds();
    syncBlinkTimer();
    emit controllerChanged();
    emit selectionChanged();
    update();
}

void CodeViewportItem::setDiffLines(const QVariantList &lines)
{
    m_diffLines = lines;
    clearDiffSelection();
    invalidateLayoutCache();
    rebuildDiffRows();
    recomputeContentBounds();
    emit diffLinesChanged();
    update();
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
    invalidateLayoutCache();
    updateMetrics();
    recomputeContentBounds();
    emit metricsChanged();
    update();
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
    update();
}

void CodeViewportItem::setTabWidth(int width)
{
    const int clamped = std::clamp(width, 1, 8);
    if (m_tabWidth == clamped) {
        return;
    }
    m_tabWidth = clamped;
    invalidateLayoutCache();
    if (m_mode != QLatin1String("editor")) {
        rebuildDiffRows();
    }
    recomputeContentBounds();
    emit metricsChanged();
    update();
}

void CodeViewportItem::setMaxImplicitHeight(int height)
{
    const int clamped = std::max(0, height);
    if (m_maxImplicitHeight == clamped) {
        return;
    }
    m_maxImplicitHeight = clamped;
    recomputeContentBounds();
}

void CodeViewportItem::setEmptyHeight(int height)
{
    const int clamped = std::max(0, height);
    if (m_emptyHeight == clamped) {
        return;
    }
    m_emptyHeight = clamped;
    recomputeContentBounds();
}

void CodeViewportItem::setReduceMotion(bool reduce)
{
    if (m_reduceMotion == reduce) {
        return;
    }
    m_reduceMotion = reduce;
    syncBlinkTimer();
    emit reduceMotionChanged();
    update();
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
    update();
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
    update();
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
        update();                                                                                                      \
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
    m_lineHeight = std::max<qreal>(20.0, std::ceil(m_fontHeight * std::max<qreal>(1.0, m_lineHeightMultiplier)));
    m_spaceAdvance = std::max<qreal>(4.0, fm.horizontalAdvance(QLatin1Char(' ')));
    m_digitAdvance = std::max<qreal>(4.0, fm.horizontalAdvance(QLatin1Char('0')));
}

void CodeViewportItem::recomputeContentBounds()
{
    const int rows = visualRowCount();
    const qreal gutterW = gutterWidthForMode();
    m_pinnedLeftInset = gutterW;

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
        || !qFuzzyCompare(m_contentWidth + 1.0, newContentWidth + 1.0);
    m_contentHeight = newContentHeight;
    m_contentWidth = newContentWidth;
    clampScroll();
    if (changed || rows >= 0) {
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
    m_layoutCache.clear();
}

std::shared_ptr<CodeViewportItem::CachedLine> CodeViewportItem::cachedLine(int row, int side, const QString &text) const
{
    const quint64 key = (quint64(std::max(0, row)) << 1) | quint64(side & 1);
    const auto it = m_layoutCache.constFind(key);
    if (it != m_layoutCache.constEnd()) {
        return it.value();
    }
    if (m_layoutCache.size() >= kMaxLayoutCacheEntries) {
        m_layoutCache.clear();
    }
    auto entry = std::make_shared<CachedLine>();
    entry->layout = std::make_shared<QTextLayout>(text, m_codeFont);
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    option.setTabStopDistance(effectiveTabWidth() * m_spaceAdvance);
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

void CodeViewportItem::drawCachedLine(QPainter *painter, CachedLine &entry, const QPointF &pos, const QColor &color,
                                      qreal dpr)
{
    if (dpr <= 1.0) {
        painter->setPen(color);
        entry.layout->draw(painter, pos);
        return;
    }
    if (!entry.outlinesBuilt) {
        buildOutlines(*entry.layout, entry.outline, entry.bitmapRuns);
        entry.outlinesBuilt = true;
    }
    drawOutlines(painter, entry.outline, entry.bitmapRuns, pos, color);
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
    update();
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
    const auto layout = layoutForLine(line - 1, 0, m_controller->lineText(line));
    const qreal caretX = layout->lineCount() > 0 ? layout->lineAt(0).cursorToX(col - 1) : 0.0;
    const qreal marginX = m_spaceAdvance * 4.0;

    if (caretX < m_contentX) {
        setContentX(std::max<qreal>(0.0, caretX - marginX));
    } else if (caretX > m_contentX + visibleCodeW) {
        setContentX(caretX - visibleCodeW + marginX);
    }
    update();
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
    m_diffSelectionSide = 0;
    m_diffAnchorRow = 0;
    m_diffAnchorCol = 0;
    m_diffCursorRow = rows - 1;
    const QString lastText =
        (m_mode == QLatin1String("split")) ? m_splitRows.last().oldText : m_unifiedRows.last().text;
    m_diffCursorCol = int(lastText.size());
    emit selectionChanged();
    update();
}

void CodeViewportItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (!qFuzzyCompare(newGeometry.width() + 1.0, oldGeometry.width() + 1.0)
        || !qFuzzyCompare(newGeometry.height() + 1.0, oldGeometry.height() + 1.0)) {
        recomputeContentBounds();
        update();
    }
}

void CodeViewportItem::itemChange(ItemChange change, const ItemChangeData &value)
{
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        if (m_windowActiveConnection) {
            disconnect(m_windowActiveConnection);
        }
        if (value.window) {
            m_windowActiveConnection = connect(value.window, &QQuickWindow::activeChanged, this, [this]() {
                syncBlinkTimer();
                update();
            });
        }
        syncBlinkTimer();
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
    QQuickPaintedItem::focusInEvent(event);
    resetCursorBlink();
    update();
}

void CodeViewportItem::focusOutEvent(QFocusEvent *event)
{
    QQuickPaintedItem::focusOutEvent(event);
    m_preeditText.clear();
    m_autoScrollTimer.stop();
    syncBlinkTimer();
    update();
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
    const auto layout = layoutForLine(row, 0, text);
    int col = 0;
    if (layout->lineCount() > 0) {
        col = layout->lineAt(0).xToCursor(localX, QTextLine::CursorBetweenCharacters);
    }
    return m_controller->offsetForPosition(row + 1, col + 1);
}

CodeViewportItem::DiffHit CodeViewportItem::diffHitAtPoint(const QPointF &pos) const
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
        hit.side = pos.x() >= paneW ? 1 : 0;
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
            m_gutterDragging = true;
            m_gutterAnchorLine = targetLine;
            m_controller->selectLineAt(targetLine);
            event->accept();
            return;
        }

        const bool consecutive = m_multiClickTimer.isValid() && m_multiClickTimer.elapsed() <= kMultiClickThresholdMs
            && (pos - m_lastClickPos).manhattanLength() <= 6.0;
        m_clickCount = consecutive ? (m_clickCount % 3) + 1 : 1;
        m_multiClickTimer.restart();
        m_lastClickPos = pos;

        const int offset = editorOffsetAtPoint(pos);
        if (m_clickCount == 2) {
            m_controller->selectWordAt(offset);
            m_dragging = false;
        } else if (m_clickCount == 3) {
            m_controller->selectLineAt(m_controller->lineForOffset(offset));
            m_dragging = false;
        } else {
            const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
            m_controller->setCursorOffset(offset, shift);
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
    update();
    event->accept();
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
                m_controller->setCursorOffset(startOff, false);
                m_controller->setCursorOffset(endOff, true);
            } else {
                m_controller->setCursorOffset(endOff, false);
                m_controller->setCursorOffset(startOff, true);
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
            const DiffHit hit = diffHitAtPoint(pos);
            m_diffCursorRow = hit.row;
            m_diffCursorCol = hit.col;
            emit selectionChanged();
            update();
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
            update();
        }
    }
    event->accept();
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
        const auto layout = layoutForLine(line - 1, 0, m_controller->lineText(line));
        const qreal x = gutterWidthForMode() + codeLeftPadding() - m_contentX
            + (layout->lineCount() > 0 ? layout->lineAt(0).cursorToX(col - 1) : 0.0);
        const qreal y = topPadding() + (line - 1) * m_lineHeight - m_contentY;
        return QRectF(x, y, kCaretWidth, m_lineHeight);
    }
    case Qt::ImCursorPosition: return editable ? (m_controller->cursorColumn() - 1) : 0;
    case Qt::ImSurroundingText: return editable ? m_controller->lineText(m_controller->cursorLine()) : QString();
    case Qt::ImCurrentSelection: return editable ? m_controller->selectedText() : QString();
    default: return QQuickPaintedItem::inputMethodQuery(query);
    }
}

void CodeViewportItem::inputMethodEvent(QInputMethodEvent *event)
{
    if (m_mode != QLatin1String("editor") || !m_controller || m_controller->readOnly()) {
        event->ignore();
        return;
    }
    m_preeditText = event->preeditString();
    const int replaceStart = event->replacementStart();
    const int replaceLength = event->replacementLength();
    if (replaceLength > 0) {
        const int base = m_controller->cursorOffset() + replaceStart;
        m_controller->setCursorOffset(base, false);
        m_controller->setCursorOffset(base + replaceLength, true);
    }
    if (!event->commitString().isEmpty()) {
        m_controller->insertText(event->commitString(), false);
    } else if (replaceLength > 0) {
        m_controller->deleteForward(false);
    }
    syncBlinkTimer();
    update();
    event->accept();
}

void CodeViewportItem::paintIndentGuides(QPainter *painter, qreal codeOriginX, qreal rowY, int indentCols,
                                         int activeGuideLevel, bool isActiveBlock, qreal hairline) const
{
    const int tab = effectiveTabWidth();
    const int levels = indentCols / tab;
    if (levels <= 1) {
        return;
    }
    const bool dark = isDarkSurface(m_underlayColor);
    const QColor normalGuide = withAlpha(m_textColor, dark ? 0.065 : 0.08);
    const QColor activeGuide = withAlpha(m_selectionColor, dark ? 0.65 : 0.55);

    const qreal dpr = window() ? std::max<qreal>(1.0, window()->effectiveDevicePixelRatio()) : 1.0;
    // Skip column 0 to avoid a second vertical rule beside the gutter.
    for (int lv = 1; lv < levels; ++lv) {
        const qreal x = snapToPixel(codeOriginX + lv * tab * m_spaceAdvance, dpr);
        const bool highlight = isActiveBlock && (lv == activeGuideLevel - 1);
        painter->fillRect(QRectF(x, rowY, hairline, m_lineHeight), highlight ? activeGuide : normalGuide);
    }
}

void CodeViewportItem::paintGutterShadow(QPainter *painter, qreal seamX, qreal top, qreal height, qreal hairline) const
{
    if (m_contentX <= 0.5) {
        return;
    }
    painter->fillRect(QRectF(seamX - hairline, top, hairline, height), m_borderColor);
    const bool dark = isDarkSurface(m_underlayColor);
    QLinearGradient grad(seamX, 0.0, seamX + kGutterShadowWidth, 0.0);
    grad.setColorAt(0.0, QColor(0, 0, 0, dark ? 76 : 22));
    grad.setColorAt(1.0, QColor(0, 0, 0, 0));
    painter->fillRect(QRectF(seamX, top, kGutterShadowWidth, height), grad);
}

void CodeViewportItem::paint(QPainter *painter)
{
    const qreal dpr = window() ? std::max<qreal>(1.0, window()->effectiveDevicePixelRatio()) : 1.0;
    const qreal hairline = 1.0 / dpr;

    painter->fillRect(boundingRect(), m_underlayColor);
    if (visualRowCount() <= 0) {
        return;
    }

    if (m_mode == QLatin1String("editor")) {
        paintEditor(painter, dpr, hairline);
    } else if (m_mode == QLatin1String("split")) {
        paintSplitDiff(painter, dpr, hairline);
    } else {
        paintUnifiedDiff(painter, dpr, hairline);
    }
}

void CodeViewportItem::paintEditor(QPainter *painter, qreal dpr, qreal hairline)
{
    if (!m_controller || !m_controller->hasDocument()) {
        return;
    }

    const int totalLines = m_controller->lineCount();
    const qreal topPad = topPadding();
    const int firstRow = std::clamp(int(std::floor((m_contentY - topPad) / m_lineHeight)), 0, totalLines - 1);
    const int lastRow =
        std::clamp(int(std::ceil((m_contentY + height() - topPad) / m_lineHeight)), firstRow, totalLines - 1);

    const qreal gutterW = gutterWidthForMode();
    const qreal codeOriginX = gutterW + codeLeftPadding() - m_contentX;
    const qreal textTopOffset = snapToPixel((m_lineHeight - m_fontHeight) * 0.5, dpr);
    const int tab = effectiveTabWidth();

    const int cursorLine = m_controller->cursorLine();
    const int cursorCol = m_controller->cursorColumn();
    const bool hasSel = m_controller->hasSelection();
    const int selStart = std::min(m_controller->cursorOffset(), m_controller->selectionAnchor());
    const int selEnd = std::max(m_controller->cursorOffset(), m_controller->selectionAnchor());

    const int activeIndentCols = TextBuffer::leadingIndentColumns(m_controller->lineText(cursorLine), tab);
    const int activeGuideLevel = activeIndentCols / tab;

    painter->save();
    painter->setClipRect(QRectF(gutterW, 0.0, std::max<qreal>(0.0, width() - gutterW), height()));

    const auto &matches = m_controller->searchMatches();
    const int currentMatchIdx = m_controller->currentMatchIndex() - 1;
    const int visibleStartOffset = m_controller->offsetForLine(firstRow + 1);
    const int visibleEndOffset =
        (lastRow + 1 < totalLines) ? m_controller->offsetForLine(lastRow + 2) : m_controller->totalLength();

    auto matchIt = std::lower_bound(matches.cbegin(), matches.cend(), visibleStartOffset,
                                    [](const QPair<int, int> &m, int off) { return m.second <= off; });

    for (int row = firstRow; row <= lastRow; ++row) {
        const int ln = row + 1;
        const qreal rowY = snapToPixel(topPad + row * m_lineHeight - m_contentY, dpr);
        const QString lineStr = m_controller->lineText(ln);
        const bool isCurrent = (ln == cursorLine);

        if (isCurrent && !hasSel) {
            painter->fillRect(QRectF(gutterW, rowY, width() - gutterW, m_lineHeight), m_currentLineColor);
        }

        int indentCols = TextBuffer::leadingIndentColumns(lineStr, tab);
        if (lineStr.trimmed().isEmpty()) {
            int prevCols = 0;
            for (int p = row - 1; p >= std::max(0, row - kIndentLookaroundLines); --p) {
                const QString prevStr = m_controller->lineText(p + 1);
                if (!prevStr.trimmed().isEmpty()) {
                    prevCols = TextBuffer::leadingIndentColumns(prevStr, tab);
                    break;
                }
            }
            int nextCols = 0;
            for (int n = row + 1; n <= std::min(totalLines - 1, row + kIndentLookaroundLines); ++n) {
                const QString nextStr = m_controller->lineText(n + 1);
                if (!nextStr.trimmed().isEmpty()) {
                    nextCols = TextBuffer::leadingIndentColumns(nextStr, tab);
                    break;
                }
            }
            indentCols = std::min(prevCols, nextCols);
        }
        paintIndentGuides(painter, codeOriginX, rowY, indentCols, activeGuideLevel, std::abs(ln - cursorLine) <= 8,
                          hairline);

        const int lineStartOff = m_controller->offsetForLine(ln);
        const int lineEndOff = lineStartOff + int(lineStr.size());

        std::shared_ptr<CachedLine> lineEntry;
        std::shared_ptr<QTextLayout> layout;
        const bool hasPreeditHere = isCurrent && !m_preeditText.isEmpty();
        if (hasPreeditHere) {
            QString composed = lineStr;
            composed.insert(std::clamp(cursorCol - 1, 0, int(lineStr.size())), m_preeditText);
            layout = std::make_shared<QTextLayout>(composed, m_codeFont);
            QTextOption option;
            option.setWrapMode(QTextOption::NoWrap);
            option.setTabStopDistance(tab * m_spaceAdvance);
            layout->setTextOption(option);
            layout->beginLayout();
            layout->createLine();
            layout->endLayout();
        } else {
            lineEntry = cachedLine(row, 0, lineStr);
            layout = lineEntry->layout;
        }

        const QTextLine textLine = layout->lineCount() > 0 ? layout->lineAt(0) : QTextLine();

        for (auto it = matchIt; it != matches.cend() && it->first <= lineEndOff; ++it) {
            if (it->second <= lineStartOff || it->first > visibleEndOffset) {
                continue;
            }
            const int sCol = std::clamp(it->first - lineStartOff, 0, int(lineStr.size()));
            const int eCol = std::clamp(it->second - lineStartOff, sCol, int(lineStr.size()));
            if (eCol > sCol && textLine.isValid()) {
                const qreal x1 = codeOriginX + textLine.cursorToX(sCol);
                const qreal x2 = codeOriginX + textLine.cursorToX(eCol);
                const bool isCurMatch = int(std::distance(matches.cbegin(), it)) == currentMatchIdx;
                painter->setPen(Qt::NoPen);
                painter->setBrush(isCurMatch ? m_searchCurrentColor : m_searchMatchColor);
                painter->drawRoundedRect(QRectF(x1, rowY + 2.0, std::max<qreal>(2.0, x2 - x1), m_lineHeight - 4.0), 2.0,
                                         2.0);
            }
        }

        if (hasSel && selEnd > lineStartOff && selStart <= lineEndOff) {
            const int sCol = std::clamp(selStart - lineStartOff, 0, int(lineStr.size()));
            const int eCol = std::clamp(selEnd - lineStartOff, 0, int(lineStr.size()));
            const qreal x1 = codeOriginX + (textLine.isValid() ? textLine.cursorToX(sCol) : 0.0);
            qreal x2 = codeOriginX + (textLine.isValid() ? textLine.cursorToX(eCol) : 0.0);
            if (selEnd > lineEndOff) {
                x2 += m_spaceAdvance * 0.65;
            }
            if (x2 > x1) {
                painter->fillRect(QRectF(x1, rowY, x2 - x1, m_lineHeight), m_selectionColor);
            }
        }

        const QPointF textPos(codeOriginX, rowY + textTopOffset);
        if (lineEntry) {
            drawCachedLine(painter, *lineEntry, textPos, m_textColor, dpr);
        } else {
            drawLayoutText(painter, *layout, textPos, m_textColor, dpr);
        }

        if (hasPreeditHere && textLine.isValid()) {
            const int preStart = std::clamp(cursorCol - 1, 0, int(lineStr.size()));
            const int preEnd = preStart + int(m_preeditText.size());
            const qreal px1 = codeOriginX + textLine.cursorToX(preStart);
            const qreal px2 = codeOriginX + textLine.cursorToX(preEnd);
            painter->fillRect(QRectF(px1, rowY + m_lineHeight - 2.0, std::max<qreal>(2.0, px2 - px1), 1.5),
                              m_cursorColor);
        }

        if (isCurrent && hasActiveFocus() && m_cursorVisible && textLine.isValid()) {
            const int caretIndex =
                std::clamp(cursorCol - 1, 0, int(lineStr.size())) + (hasPreeditHere ? int(m_preeditText.size()) : 0);
            const qreal caretX = snapToPixel(codeOriginX + textLine.cursorToX(caretIndex), dpr);
            const qreal caretTop = snapToPixel(rowY + textTopOffset + 0.5, dpr);
            const qreal caretH = snapToPixel(std::max<qreal>(12.0, m_fontHeight - 1.0), dpr);
            const bool readOnly = m_controller->readOnly();
            const QColor caretCol = readOnly ? withAlpha(m_gutterTextColor, 0.75) : m_cursorColor;
            painter->setPen(Qt::NoPen);
            painter->setBrush(caretCol);
            painter->drawRoundedRect(QRectF(caretX, caretTop, readOnly ? 1.5 : kCaretWidth, caretH), 1.0, 1.0);
        }
    }
    painter->restore();

    painter->save();
    painter->fillRect(QRectF(0.0, 0.0, gutterW, height()), m_underlayColor);
    QFont gutterFont = m_codeFont;
    gutterFont.setPointSizeF(std::max<qreal>(9.0, m_codeFont.pointSizeF() > 0 ? m_codeFont.pointSizeF() - 0.5 : 12.0));
    if (m_codeFont.pixelSize() > 0) {
        gutterFont.setPixelSize(std::max(10, m_codeFont.pixelSize() - 1));
    }
    QFont normalGutterFont = gutterFont;
    normalGutterFont.setWeight(QFont::Normal);
    QFont activeGutterFont = gutterFont;
    activeGutterFont.setWeight(QFont::Medium);
    const QFontMetricsF normalGutterFm(normalGutterFont);
    const QFontMetricsF activeGutterFm(activeGutterFont);
    const qreal codeAscent = QFontMetricsF(m_codeFont).ascent();
    const qreal gutterRightEdge = gutterW - kEditorGutterTrailingPad;

    for (int row = firstRow; row <= lastRow; ++row) {
        const int ln = row + 1;
        const qreal rowY = snapToPixel(topPad + row * m_lineHeight - m_contentY, dpr);
        const bool isCurrent = (ln == cursorLine);

        if (isCurrent && !hasSel) {
            painter->fillRect(QRectF(0.0, rowY, gutterW, m_lineHeight), m_currentLineColor);
        }

        const QString status = m_controller->gitStatusAt(ln);
        const bool added = status == QLatin1String("added");
        if (added || status == QLatin1String("modified")) {
            const qreal nextRowY = snapToPixel(topPad + (row + 1) * m_lineHeight - m_contentY, dpr);
            const qreal top = rowY + (m_controller->gitStatusAt(ln - 1) == status ? 0.0 : kGitStripeEndInset);
            const qreal bottom = nextRowY - (m_controller->gitStatusAt(ln + 1) == status ? 0.0 : kGitStripeEndInset);
            painter->fillRect(QRectF(0.0, top, kGitStripeWidth, bottom - top),
                              added ? m_gitAddedColor : m_gitModifiedColor);
        }
        if (m_controller->deletionBeforeAt(ln)) {
            QPolygonF marker;
            marker << QPointF(0.0, rowY - 2.5) << QPointF(6.0, rowY) << QPointF(0.0, rowY + 2.5);
            painter->setPen(Qt::NoPen);
            painter->setBrush(m_gitDeletedColor);
            painter->drawPolygon(marker);
        }

        const QString numStr = QString::number(ln);
        const qreal baselineY = snapToPixel(rowY + textTopOffset + codeAscent, dpr);
        const qreal advance = (isCurrent ? activeGutterFm : normalGutterFm).horizontalAdvance(numStr);
        drawGutterNumber(painter, isCurrent ? activeGutterFont : normalGutterFont,
                         QPointF(snapToPixel(gutterRightEdge - advance, dpr), baselineY), numStr,
                         isCurrent ? m_gutterActiveTextColor : m_gutterTextColor, dpr);
    }

    paintGutterShadow(painter, gutterW, 0.0, height(), hairline);
    painter->restore();
}

void CodeViewportItem::paintUnifiedDiff(QPainter *painter, qreal dpr, qreal hairline)
{
    const int totalRows = int(m_unifiedRows.size());
    const qreal topPad = topPadding();
    const int firstRow = std::clamp(int(std::floor((m_contentY - topPad) / m_lineHeight)), 0, totalRows - 1);
    const int lastRow =
        std::clamp(int(std::ceil((m_contentY + height() - topPad) / m_lineHeight)), firstRow, totalRows - 1);

    const qreal gutterW = gutterWidthForMode();
    const qreal singleColW = (gutterW - kGitStripeWidth - 2.0) * 0.5;
    const qreal codeOriginX = gutterW + codeLeftPadding() - m_contentX;
    const qreal textTopOffset = snapToPixel((m_lineHeight - m_fontHeight) * 0.5, dpr);
    const int tab = effectiveTabWidth();

    int selR1 = m_diffAnchorRow, selC1 = m_diffAnchorCol, selR2 = m_diffCursorRow, selC2 = m_diffCursorCol;
    const bool hasSel = hasDiffSelection();
    if (hasSel && (selR1 > selR2 || (selR1 == selR2 && selC1 > selC2))) {
        std::swap(selR1, selR2);
        std::swap(selC1, selC2);
    }

    painter->save();
    painter->setClipRect(QRectF(gutterW, 0.0, std::max<qreal>(0.0, width() - gutterW), height()));
    for (int row = firstRow; row <= lastRow; ++row) {
        const UnifiedRow &item = m_unifiedRows.at(row);
        const qreal rowY = snapToPixel(topPad + row * m_lineHeight - m_contentY, dpr);

        if (item.kind == QLatin1String("add")) {
            painter->fillRect(QRectF(gutterW, rowY, width() - gutterW, m_lineHeight), m_diffAddTintColor);
        } else if (item.kind == QLatin1String("delete")) {
            painter->fillRect(QRectF(gutterW, rowY, width() - gutterW, m_lineHeight), m_diffDeleteTintColor);
        }

        paintIndentGuides(painter, codeOriginX, rowY, TextBuffer::leadingIndentColumns(item.text, tab), 0, false,
                          hairline);

        const auto lineEntry = cachedLine(row, 0, item.text);
        const auto &layout = lineEntry->layout;
        if (hasSel && row >= selR1 && row <= selR2 && layout->lineCount() > 0) {
            const QTextLine tl = layout->lineAt(0);
            const int s = (row == selR1) ? std::clamp(selC1, 0, int(item.text.size())) : 0;
            const int e = (row == selR2) ? std::clamp(selC2, 0, int(item.text.size())) : int(item.text.size());
            const qreal x1 = codeOriginX + tl.cursorToX(s);
            qreal x2 = codeOriginX + tl.cursorToX(e);
            if (row < selR2) x2 += m_spaceAdvance * 0.65;
            if (x2 > x1) {
                painter->fillRect(QRectF(x1, rowY, x2 - x1, m_lineHeight), m_selectionColor);
            }
        }

        const QColor linePen = item.kind == QLatin1String("add") ? m_gitAddedColor
            : item.kind == QLatin1String("delete")               ? m_gitDeletedColor
                                                                 : m_textColor;
        drawCachedLine(painter, *lineEntry, QPointF(codeOriginX, rowY + textTopOffset), linePen, dpr);
    }
    painter->restore();

    painter->save();
    painter->fillRect(QRectF(0.0, 0.0, gutterW, height()), m_underlayColor);
    QFont gutterFont = m_codeFont;
    if (m_codeFont.pixelSize() > 0) {
        gutterFont.setPixelSize(std::max(10, m_codeFont.pixelSize() - 1));
    }
    const QFontMetricsF gutterFm(gutterFont);
    const qreal codeAscent = QFontMetricsF(m_codeFont).ascent();
    const qreal oldColRight = kGitStripeWidth + singleColW - 4.0;
    const qreal newColRight = kGitStripeWidth + singleColW * 2.0 - 6.0;
    painter->setFont(gutterFont);

    for (int row = firstRow; row <= lastRow; ++row) {
        const UnifiedRow &item = m_unifiedRows.at(row);
        const qreal rowY = snapToPixel(topPad + row * m_lineHeight - m_contentY, dpr);
        const qreal baselineY = snapToPixel(rowY + textTopOffset + codeAscent, dpr);

        if (item.kind == QLatin1String("add")) {
            painter->fillRect(QRectF(0.0, rowY, gutterW, m_lineHeight), m_diffAddTintColor);
            painter->fillRect(QRectF(0.0, rowY, kGitStripeWidth, m_lineHeight), m_gitAddedColor);
        } else if (item.kind == QLatin1String("delete")) {
            painter->fillRect(QRectF(0.0, rowY, gutterW, m_lineHeight), m_diffDeleteTintColor);
            painter->fillRect(QRectF(0.0, rowY, kGitStripeWidth, m_lineHeight), m_gitDeletedColor);
        }

        if (item.oldLine > 0) {
            const QString numStr = QString::number(item.oldLine);
            drawGutterNumber(painter, gutterFont,
                             QPointF(snapToPixel(oldColRight - gutterFm.horizontalAdvance(numStr), dpr), baselineY),
                             numStr, item.kind == QLatin1String("delete") ? m_gitDeletedColor : m_gutterTextColor, dpr);
        }
        if (item.newLine > 0) {
            const QString numStr = QString::number(item.newLine);
            drawGutterNumber(painter, gutterFont,
                             QPointF(snapToPixel(newColRight - gutterFm.horizontalAdvance(numStr), dpr), baselineY),
                             numStr, item.kind == QLatin1String("add") ? m_gitAddedColor : m_gutterTextColor, dpr);
        }
    }

    paintGutterShadow(painter, gutterW, 0.0, height(), hairline);
    painter->restore();
}

void CodeViewportItem::paintSplitDiff(QPainter *painter, qreal dpr, qreal hairline)
{
    const int totalRows = int(m_splitRows.size());
    const qreal topPad = topPadding();
    const int firstRow = std::clamp(int(std::floor((m_contentY - topPad) / m_lineHeight)), 0, totalRows - 1);
    const int lastRow =
        std::clamp(int(std::ceil((m_contentY + height() - topPad) / m_lineHeight)), firstRow, totalRows - 1);

    const qreal paneW = std::max<qreal>(1.0, std::floor((width() - hairline) * 0.5));
    const qreal rightPaneX = paneW + hairline;
    const qreal rightPaneW = std::max<qreal>(0.0, width() - rightPaneX);
    const qreal gutterW = gutterWidthForMode();
    const qreal textTopOffset = snapToPixel((m_lineHeight - m_fontHeight) * 0.5, dpr);
    const int tab = effectiveTabWidth();

    int selR1 = m_diffAnchorRow, selC1 = m_diffAnchorCol, selR2 = m_diffCursorRow, selC2 = m_diffCursorCol;
    const bool hasSel = hasDiffSelection();
    if (hasSel && (selR1 > selR2 || (selR1 == selR2 && selC1 > selC2))) {
        std::swap(selR1, selR2);
        std::swap(selC1, selC2);
    }

    QFont gutterFont = m_codeFont;
    if (m_codeFont.pixelSize() > 0) {
        gutterFont.setPixelSize(std::max(10, m_codeFont.pixelSize() - 1));
    }
    const QFontMetricsF gutterFm(gutterFont);
    const qreal codeAscent = QFontMetricsF(m_codeFont).ascent();

    const auto paintHalf = [&](int side, qreal originX, qreal halfW) {
        const qreal codeX = originX + gutterW;
        const qreal codeW = std::max<qreal>(0.0, halfW - gutterW);
        const qreal codeOriginX = codeX + codeLeftPadding() - m_contentX;

        painter->save();
        painter->setClipRect(QRectF(codeX, 0.0, codeW, height()));
        for (int row = firstRow; row <= lastRow; ++row) {
            const SplitRow &item = m_splitRows.at(row);
            const qreal rowY = snapToPixel(topPad + row * m_lineHeight - m_contentY, dpr);
            const bool changed = (side == 0) ? item.oldChanged : item.newChanged;
            const QString &text = (side == 0) ? item.oldText : item.newText;

            if (changed) {
                painter->fillRect(QRectF(codeX, rowY, codeW, m_lineHeight),
                                  side == 0 ? m_diffDeleteTintColor : m_diffAddTintColor);
            }

            paintIndentGuides(painter, codeOriginX, rowY, TextBuffer::leadingIndentColumns(text, tab), 0, false,
                              hairline);

            const auto lineEntry = cachedLine(row, side, text);
            const auto &layout = lineEntry->layout;
            if (hasSel && m_diffSelectionSide == side && row >= selR1 && row <= selR2 && layout->lineCount() > 0) {
                const QTextLine tl = layout->lineAt(0);
                const int s = (row == selR1) ? std::clamp(selC1, 0, int(text.size())) : 0;
                const int e = (row == selR2) ? std::clamp(selC2, 0, int(text.size())) : int(text.size());
                const qreal x1 = codeOriginX + tl.cursorToX(s);
                qreal x2 = codeOriginX + tl.cursorToX(e);
                if (row < selR2) x2 += m_spaceAdvance * 0.65;
                if (x2 > x1) {
                    painter->fillRect(QRectF(x1, rowY, x2 - x1, m_lineHeight), m_selectionColor);
                }
            }

            drawCachedLine(painter, *lineEntry, QPointF(codeOriginX, rowY + textTopOffset),
                           changed ? (side == 0 ? m_gitDeletedColor : m_gitAddedColor) : m_textColor, dpr);
        }
        painter->restore();

        painter->save();
        painter->setClipRect(QRectF(originX, 0.0, halfW, height()));
        painter->fillRect(QRectF(originX, 0.0, gutterW, height()), m_underlayColor);
        painter->setFont(gutterFont);
        for (int row = firstRow; row <= lastRow; ++row) {
            const SplitRow &item = m_splitRows.at(row);
            const qreal rowY = snapToPixel(topPad + row * m_lineHeight - m_contentY, dpr);
            const bool changed = (side == 0) ? item.oldChanged : item.newChanged;
            const int lineNum = (side == 0) ? item.oldLine : item.newLine;
            if (changed) {
                painter->fillRect(QRectF(originX, rowY, gutterW, m_lineHeight),
                                  side == 0 ? m_diffDeleteTintColor : m_diffAddTintColor);
                painter->fillRect(QRectF(originX, rowY, kGitStripeWidth, m_lineHeight),
                                  side == 0 ? m_gitDeletedColor : m_gitAddedColor);
            }
            if (lineNum > 0) {
                const QString numStr = QString::number(lineNum);
                const qreal baselineY = snapToPixel(rowY + textTopOffset + codeAscent, dpr);
                const qreal rightEdge = originX + gutterW - 8.0;
                drawGutterNumber(painter, gutterFont,
                                 QPointF(snapToPixel(rightEdge - gutterFm.horizontalAdvance(numStr), dpr), baselineY),
                                 numStr,
                                 changed ? (side == 0 ? m_gitDeletedColor : m_gitAddedColor) : m_gutterTextColor, dpr);
            }
        }
        paintGutterShadow(painter, originX + gutterW, 0.0, height(), hairline);
        painter->restore();
    };

    paintHalf(0, 0.0, paneW);
    painter->fillRect(QRectF(paneW, 0.0, hairline, height()), m_borderColor);
    paintHalf(1, rightPaneX, rightPaneW);
}
