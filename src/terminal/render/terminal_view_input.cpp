#include "terminal/render/terminal_view.h"

#include "terminal/render/terminal_ime_anchor_resolver.h"
#include "terminal/render/terminal_input_routing.h"
#include "terminal/render/terminal_scene_graph.h"

#include "terminal/api/terminal_session.h"
#include "terminal/shared/terminal_paste.h"
#include "terminal/terminal_constants.h"

#include <QBuffer>
#include <QClipboard>
#include <QDropEvent>
#include <QImage>
#include <QMimeData>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QHoverEvent>
#include <QInputEvent>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QStyleHints>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace span::terminal {

namespace {

constexpr qreal kWheelNotchDelta = 120.0;
constexpr qint64 kWheelResetMs = 200;
constexpr qint64 kWheelFastMs = 60;
constexpr qreal kWheelFastBoost = 0.6;
constexpr qreal kWheelFastMaxVelocity = 4.5;
constexpr qint64 kWheelSteadyMs = 120;
constexpr qreal kWheelSteadyBoost = 0.25;
constexpr qreal kWheelSteadyMaxVelocity = 3.0;
constexpr qreal kWheelDecay = 0.2;

bool isUrlDelimiterCodepoint(char32_t cp) noexcept
{
    return cp == U' ' || cp == U'\t' || cp == U'\n' || cp == U'\r' || cp == U'\f' || cp == U'\v' || cp == U'<'
        || cp == U'>' || cp == U'"' || cp == U'\'';
}

bool isUrlDelimiterCell(const Line &line, int index) noexcept
{
    const Cell &cell = line.cells.at(index);
    if (cell.isEmptyText()) return true;
    return cell.isSingleCodepoint() && isUrlDelimiterCodepoint(cell.codepoint());
}

QString linkInLine(const Line &line, int column)
{
    if (column < 0 || column >= line.cells.size()) return {};
    int owner = column;
    while (owner > 0 && line.cells.at(owner).continuation()) --owner;
    const QString explicitLink = line.cellHyperlink(owner);
    if (!explicitLink.isEmpty()) return explicitLink;

    if (line.cells.at(owner).continuation() || isUrlDelimiterCell(line, owner)) return {};

    int tokenStart = owner;
    while (tokenStart > 0) {
        int prev = tokenStart - 1;
        while (prev > 0 && line.cells.at(prev).continuation()) --prev;
        if (line.cells.at(prev).continuation() || isUrlDelimiterCell(line, prev)) break;
        tokenStart = prev;
    }
    int tokenEnd = owner + 1;
    while (tokenEnd < line.cells.size()) {
        if (line.cells.at(tokenEnd).continuation()) {
            ++tokenEnd;
            continue;
        }
        if (isUrlDelimiterCell(line, tokenEnd)) break;
        ++tokenEnd;
    }

    QString token;
    token.reserve(tokenEnd - tokenStart);
    int hoveredStart = 0;
    int hoveredEnd = 0;
    for (int index = tokenStart; index < tokenEnd; ++index) {
        const Cell &cell = line.cells.at(index);
        if (cell.continuation()) continue;
        const int cellStart = int(token.size());
        if (cell.isEmptyText()) {
            token.append(QLatin1Char(' '));
        } else {
            line.appendCellText(index, token);
        }
        if (index == owner) {
            hoveredStart = cellStart;
            hoveredEnd = int(token.size());
        }
    }
    if (!token.contains(QLatin1StringView("://"))) return {};

    static const QRegularExpression urlPattern(QStringLiteral(R"(\bhttps?://[^\s<>\"']+)"),
                                               QRegularExpression::CaseInsensitiveOption);
    static const QString trailingPunctuation = QStringLiteral(".,;:!?)]}");
    QRegularExpressionMatchIterator matches = urlPattern.globalMatch(token);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        const int start = int(match.capturedStart());
        int end = int(match.capturedEnd());
        while (end > start && trailingPunctuation.contains(token.at(end - 1))) --end;
        if (hoveredStart < end && hoveredEnd > start) return token.mid(start, end - start);
    }
    return {};
}

} // namespace

void TerminalView::setShortcutBindings(const QVariantMap &bindings)
{
    if (m_shortcutBindings == bindings) {
        return;
    }
    m_shortcutBindings = bindings;
    m_shortcutTable = TerminalInputRouting::shortcutTable(bindings);
    emit shortcutBindingsChanged();
}

void TerminalView::setApplicationBindings(const QVariantMap &bindings)
{
    if (m_applicationBindings == bindings) {
        return;
    }
    m_applicationBindings = bindings;
    m_applicationTable = TerminalInputRouting::shortcutTable(bindings);
    emit applicationBindingsChanged();
}

bool TerminalView::handleShortcut(QKeyEvent *event)
{
    QStringList applicable;
    for (const QString &action : TerminalInputRouting::shortcutActions(event, m_shortcutTable)) {
        const bool promptAction = action == kActionPreviousPrompt || action == kActionNextPrompt;
        if (action == kActionCopy ? hasSelection() : promptAction ? frame().promptMarks : true) {
            applicable.append(action);
        }
    }
    if (applicable.isEmpty()) {
        return false;
    }
    event->accept();
    if (event->isAutoRepeat()) {
        return true;
    }
    for (const QString &action : applicable) {
        if (action == kActionCopy) {
            copySelection();
        } else if (action == kActionPaste) {
            pasteClipboard();
        } else if (action == kActionPreviousPrompt) {
            revealPrompt(-1);
        } else if (action == kActionNextPrompt) {
            revealPrompt(1);
        } else {
            emit shortcutActivated(action);
        }
    }
    return true;
}

void TerminalView::revealPrompt(int direction)
{
    if (ownsRenderConsumer()) m_session->scrollToPrompt(m_renderConsumerToken, direction);
}

void TerminalView::copySelection()
{
    copyText(selectedText());
}

void TerminalView::copyText(const QString &text)
{
    if (!text.isEmpty()) QGuiApplication::clipboard()->setText(text);
}

namespace {

QStringList localFiles(const QMimeData *mime)
{
    QStringList files;
    if (!mime || !mime->hasUrls()) return files;
    for (const QUrl &url : mime->urls()) {
        if (url.isLocalFile()) files.append(url.toLocalFile());
    }
    return files;
}

QByteArray clipboardPng(const QMimeData *mime)
{
    const QString png = QString(span::terminal::kPasteMimePng);
    if (mime->hasFormat(png)) return mime->data(png);
    const QImage image = qvariant_cast<QImage>(mime->imageData());
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (image.isNull() || !buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) return {};
    return bytes;
}

} // namespace

void TerminalView::pasteClipboard()
{
    if (!ownsRenderConsumer() || !m_session->running()) return;
    const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
    if (!mime) return;
    const QStringList files = localFiles(mime);
    const QString text = mime->text();
    switch (classifyClipboard(!files.isEmpty(), !text.isEmpty(), mime->hasImage())) {
    case ClipboardPasteKind::Files: m_session->pasteFiles(files); break;
    case ClipboardPasteKind::Text: m_session->pasteClipboard(text, {}); break;
    case ClipboardPasteKind::Image: m_session->pasteClipboard({}, clipboardPng(mime)); break;
    case ClipboardPasteKind::Nothing: return;
    }
    noteCursorHoldRestart();
}

bool TerminalView::acceptsDrop(const QMimeData *mime) const
{
    return ownsRenderConsumer() && m_session->running() && mime
        && (!localFiles(mime).isEmpty() || !mime->text().isEmpty());
}

void TerminalView::dragEnterEvent(QDragEnterEvent *event)
{
    dragMoveEvent(event);
}

void TerminalView::dragMoveEvent(QDragMoveEvent *event)
{
    if (!acceptsDrop(event->mimeData())) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

void TerminalView::dropEvent(QDropEvent *event)
{
    const QMimeData *mime = event->mimeData();
    if (!acceptsDrop(mime)) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
    const QStringList files = localFiles(mime);
    if (!files.isEmpty())
        m_session->pasteFiles(files);
    else
        m_session->paste(mime->text());
    forceActiveFocus(Qt::OtherFocusReason);
    noteCursorHoldRestart();
}

bool TerminalView::event(QEvent *event)
{
    if (event && event->type() == QEvent::ShortcutOverride && hasActiveFocus() && ownsRenderConsumer()
        && m_session->running()
        && TerminalInputRouting::claimsShortcutOverride(static_cast<QKeyEvent *>(event), m_shortcutTable,
                                                        m_applicationTable)) {
        event->accept();
        return true;
    }
    return QQuickItem::event(event);
}

void TerminalView::keyPressEvent(QKeyEvent *event)
{
    if (!ownsRenderConsumer()) {
        event->ignore();
        return;
    }
    // Skip shortcuts on AltGr (produces layout chars); allow shortcuts on exited sessions.
    if (!m_imeComposition.active() && !m_altGrActive && !TerminalInputRouting::identifiesAltGr(event)
        && handleShortcut(event)) {
        return;
    }
    if (!m_session->running()) {
        event->ignore();
        return;
    }

    // Suppress raw key events while IME is composing.
    if (m_imeComposition.active()) {
        event->accept();
        return;
    }
    if (TerminalInputRouting::identifiesAltGr(event)) {
        m_altGrActive = true;
        if (event->text().isEmpty()) {
            event->accept();
            return;
        }
    }

    const std::optional<TerminalKeyStroke> stroke = TerminalInputRouting::translateKey(
        event, m_altGrActive, event->isAutoRepeat() ? TerminalKeyEvent::Repeat : TerminalKeyEvent::Press);
    const Qt::KeyboardModifiers modifiers = stroke ? stroke->modifiers : Qt::NoModifier;
    // Plain Ctrl+C is fixed (copy selection or interrupt), never a configurable shortcut.
    if (TerminalInputRouting::isPlainCtrlC(event, modifiers)) {
        if (event->isAutoRepeat()) {
            event->accept();
            return;
        }
        if (hasSelection()) {
            copySelection();
            event->accept();
            return;
        }
        clearSelection();
        m_session->interrupt();
        noteCursorHoldRestart();
        event->accept();
        return;
    }

    if (!stroke) {
        event->ignore();
        return;
    }
    clearSelection();
    m_forwardedKeys.insert(TerminalInputRouting::physicalKey(event));
    m_session->sendKeyStroke(*stroke);
    noteCursorHoldRestart();
    event->accept();
}

void TerminalView::keyReleaseEvent(QKeyEvent *event)
{
    if (!ownsRenderConsumer() || !m_session->running() || event->isAutoRepeat()) {
        event->accept();
        return;
    }
    const bool altGrRelease = TerminalInputRouting::identifiesAltGr(event);
    if (!m_forwardedKeys.remove(TerminalInputRouting::physicalKey(event))) {
        // Only forward key releases for presses that actually reached the session.
        if (altGrRelease) {
            m_altGrActive = false;
            event->accept();
        } else {
            event->ignore();
        }
        return;
    }
    const std::optional<TerminalKeyStroke> stroke =
        TerminalInputRouting::translateKey(event, m_altGrActive, TerminalKeyEvent::Release);
    if (altGrRelease) m_altGrActive = false;
    if (!stroke) {
        event->ignore();
        return;
    }
    m_session->sendKeyStroke(*stroke);
    event->accept();
}

void TerminalView::mousePressEvent(QMouseEvent *event)
{
    finishImeComposition();
    forceActiveFocus(Qt::MouseFocusReason);
    if (!useLocalMouse(event)) {
        forwardMouse(event, true);
        event->accept();
        return;
    }
    if (event->button() == Qt::MiddleButton) {
        pasteClipboard();
        event->accept();
        return;
    }
    if (event->button() == Qt::RightButton) {
        emit contextMenuRequested(event->position().x(), event->position().y(), linkAt(pointAt(event->position())));
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }
    const QString pressedLink = linkAt(pointAt(event->position()));
    if (!pressedLink.isEmpty()) {
        clearSelection();
        m_pressedLink = pressedLink;
        m_linkPressPosition = event->position();
        event->accept();
        return;
    }
    sendSelectionEvent(TerminalSelectionEvent::Kind::Press, event);
    m_selecting = true;
    event->accept();
}

void TerminalView::mouseDoubleClickEvent(QMouseEvent *event)
{
    finishImeComposition();
    if (useLocalMouse(event) && event->button() == Qt::LeftButton) {
        event->accept();
        return;
    }
    QQuickItem::mouseDoubleClickEvent(event);
}

void TerminalView::mouseMoveEvent(QMouseEvent *event)
{
    if (!useLocalMouse(event)) {
        forwardMouse(event, false);
        event->accept();
        return;
    }
    if (!m_pressedLink.isEmpty()) {
        const qreal dragDistance = (event->position() - m_linkPressPosition).manhattanLength();
        if (dragDistance < QGuiApplication::styleHints()->startDragDistance()) {
            event->accept();
            return;
        }
        m_pressedLink.clear();
        QMouseEvent press(QEvent::MouseButtonPress, m_linkPressPosition, event->scenePosition(),
                          event->globalPosition(), Qt::LeftButton, Qt::LeftButton, event->modifiers());
        press.setTimestamp(event->timestamp());
        sendSelectionEvent(TerminalSelectionEvent::Kind::Press, &press);
        m_selecting = true;
    }
    if (!m_selecting) {
        event->ignore();
        return;
    }
    sendSelectionEvent(TerminalSelectionEvent::Kind::Drag, event);
    event->accept();
}

void TerminalView::mouseReleaseEvent(QMouseEvent *event)
{
    if (!useLocalMouse(event)) {
        forwardMouse(event, false);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && !m_pressedLink.isEmpty()) {
        const QString pressedLink = m_pressedLink;
        m_pressedLink.clear();
        if (linkAt(pointAt(event->position())) == pressedLink) emit linkActivated(pressedLink);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_selecting) {
        m_selecting = false;
        sendSelectionEvent(TerminalSelectionEvent::Kind::Release, event);
        event->accept();
        return;
    }
    event->ignore();
}

void TerminalView::mouseUngrabEvent()
{
    m_pressedLink.clear();
    cancelSelectionGesture();
    QQuickItem::mouseUngrabEvent();
}

void TerminalView::wheelEvent(QWheelEvent *event)
{
    if (!ownsRenderConsumer()) {
        event->ignore();
        return;
    }
    finishImeComposition();

    const qreal angleRows = qreal(event->angleDelta().y()) / kWheelNotchDelta;
    const qreal pixelRows = qreal(event->pixelDelta().y()) / std::max<qreal>(1.0, m_fontSet.cellHeight());
    if (qFuzzyIsNull(angleRows) && qFuzzyIsNull(pixelRows)) {
        const qreal angleColumns = qreal(event->angleDelta().x()) / kWheelNotchDelta;
        const qreal pixelColumns = qreal(event->pixelDelta().x()) / std::max<qreal>(1.0, m_fontSet.cellWidth());
        if ((qFuzzyIsNull(angleColumns) && qFuzzyIsNull(pixelColumns)) || useLocalMouse(event)) {
            event->ignore();
            return;
        }
        m_protocolWheelColumnRemainder += !qFuzzyIsNull(angleColumns) ? angleColumns : pixelColumns;
        const int steps = int(std::trunc(m_protocolWheelColumnRemainder));
        m_protocolWheelColumnRemainder -= steps;
        const TerminalViewportCell point = liveCellAt(event->position());
        const TerminalMouseButton button = steps > 0 ? TerminalMouseButton::WheelLeft : TerminalMouseButton::WheelRight;
        const int modifiers = int(TerminalInputRouting::physicalMouseModifiers(event->modifiers()));
        for (int index = 0; index < std::abs(steps); ++index) {
            m_session->sendMouseButton(int(button), true, point.row, point.column, modifiers);
        }
        event->accept();
        return;
    }

    if (!useLocalMouse(event)) {
        m_protocolWheelStepRemainder += !qFuzzyIsNull(angleRows) ? angleRows : pixelRows;
        const int steps = int(std::trunc(m_protocolWheelStepRemainder));
        if (steps == 0) {
            event->accept();
            return;
        }
        m_protocolWheelStepRemainder -= steps;
        const TerminalViewportCell point = liveCellAt(event->position());
        const TerminalMouseButton button = steps > 0 ? TerminalMouseButton::WheelUp : TerminalMouseButton::WheelDown;
        const int modifiers = int(TerminalInputRouting::physicalMouseModifiers(event->modifiers()));
        for (int index = 0; index < std::abs(steps); ++index) {
            m_session->sendMouseButton(int(button), true, point.row, point.column, modifiers);
        }
        event->accept();
        return;
    }

    const bool precise = qFuzzyIsNull(angleRows);
    qreal rows = pixelRows;
    if (!precise) {
        const int scrollLines = QGuiApplication::styleHints()->wheelScrollLines();
        if (scrollLines == 0) {
            event->ignore();
            return;
        }
        const int rowsPerNotch = scrollLines < 0 || scrollLines > 10000 ? std::max(1, frame().rows - 1) : scrollLines;
        rows = angleRows * rowsPerNotch;
    }

    if (frame().alternateScreen && !event->modifiers().testFlag(Qt::ShiftModifier)) {
        m_wheelStepRemainder += rows;
        const int keyRows = int(std::trunc(m_wheelStepRemainder));
        m_wheelStepRemainder -= keyRows;
        if (m_session->running()) {
            for (const TerminalKeyStroke &stroke : TerminalInputRouting::alternateScrollKeys(keyRows))
                m_session->sendKeyStroke(stroke);
        }
        event->accept();
        return;
    }

    if (qFuzzyIsNull(rows)) {
        event->accept();
        return;
    }
    if (rows > 0 ? m_scroll.top() <= double(m_scroll.firstLine()) && !m_scroll.animating()
                 : m_scroll.atBottom() && !m_scroll.animating()) {
        event->ignore();
        return;
    }
    if (precise) {
        if (m_scroll.scrollTo(m_scroll.top() - rows)) handleScrollMoved();
        event->accept();
        return;
    }
    const qreal direction = rows > 0 ? 1.0 : -1.0;
    const qint64 elapsedMs =
        m_wheelVelocityClock.isValid() ? m_wheelVelocityClock.restart() : std::numeric_limits<qint64>::max();
    if (elapsedMs > kWheelResetMs || !qFuzzyCompare(direction, m_lastWheelDirection)) {
        m_wheelVelocity = 1.0;
    } else if (elapsedMs < kWheelFastMs) {
        const qreal boost = qreal(kWheelFastMs - elapsedMs) / qreal(kWheelFastMs) * kWheelFastBoost;
        m_wheelVelocity = std::min(kWheelFastMaxVelocity, m_wheelVelocity + boost);
    } else if (elapsedMs < kWheelSteadyMs) {
        m_wheelVelocity = std::min(kWheelSteadyMaxVelocity, m_wheelVelocity + kWheelSteadyBoost);
    } else {
        m_wheelVelocity = std::max(1.0, m_wheelVelocity - kWheelDecay);
    }
    m_lastWheelDirection = direction;
    rows *= m_wheelVelocity;

    if (m_scroll.animateBy(-rows, m_scrollClock.elapsed())) handleScrollMoved();
    if (m_scroll.animating() && window()) window()->update();
    event->accept();
}

void TerminalView::inputMethodEvent(QInputMethodEvent *event)
{
    if (!ownsRenderConsumer() || !m_session->running()) {
        event->ignore();
        return;
    }

    const QString preedit = event->preeditString();
    const QString commit = event->commitString();
    const bool hasCommit = !commit.isEmpty();
    const bool hasPreedit = !preedit.isEmpty();

    // Windows IME can commit one segment and open a new preedit in the same event.
    if (hasCommit) {
        clearSelection();
        m_session->sendText(commit);
        noteCursorHoldRestart();
    }
    if (hasPreedit) {
        clearSelection();
    }
    m_imeComposition.update(preedit, event->attributes());
    reanchorComposition();
    scheduleFrameUpdate();
    update();
    updateCursorAnimation();
    updateInputMethodQueries(Qt::ImCursorRectangle | Qt::ImAnchorRectangle | Qt::ImInputItemClipRectangle);
    event->accept();
}

QVariant TerminalView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (query == Qt::ImEnabled) {
        // Qt caches ImEnabled; Windows detaches IME while false so Ctrl+Space reaches child—always notify on change.
        return ownsRenderConsumer() && m_session->running();
    }
    if (query == Qt::ImHints) {
        return QVariant(int(Qt::ImhMultiLine | Qt::ImhNoAutoUppercase | Qt::ImhPreferLowercase));
    }
    if (query == Qt::ImInputItemClipRectangle) {
        return boundingRect().intersected(clipRect());
    }
    if (query == Qt::ImCursorRectangle) {
        if (m_imeComposition.active()) {
            return compositionCursorRectangle();
        }
        const std::optional<Cursor> cursor = inputMethodCursor();
        if (!cursor) {
            return QRectF();
        }
        return QRectF(cursor->column * cellWidth(), cursor->row * cellHeight(), cellWidth(), cellHeight());
    }
    if (query == Qt::ImAnchorRectangle) {
        return inputMethodQuery(Qt::ImCursorRectangle);
    }
    if (query == Qt::ImCursorPosition || query == Qt::ImAnchorPosition || query == Qt::ImSurroundingText
        || query == Qt::ImCurrentSelection || query == Qt::ImAbsolutePosition || query == Qt::ImTextBeforeCursor
        || query == Qt::ImTextAfterCursor) {
        QString lineText;
        int cursorInLine = 0;
        const std::optional<Cursor> cursor = inputMethodCursor();
        const qsizetype cursorLine = cursor ? frame().viewportRow + qsizetype(cursor->row) : -1;
        if (cursor && cursor->row >= 0 && cursorLine < frame().lines.size()) {
            const Line &line = frame().lines.at(cursorLine);
            int column = 0;
            for (int i = 0; i < line.cells.size(); ++i) {
                const Cell &cell = line.cells.at(i);
                if (cell.width() <= 0) {
                    continue;
                }
                const qsizetype before = lineText.size();
                line.appendCellText(i, lineText);
                if (column < cursor->column) {
                    cursorInLine += int(lineText.size() - before);
                }
                column += std::max(1, cell.width());
            }
            cursorInLine = std::clamp(cursorInLine, 0, int(lineText.size()));
        }
        if (query == Qt::ImSurroundingText) {
            return lineText;
        }
        if (query == Qt::ImCursorPosition || query == Qt::ImAnchorPosition || query == Qt::ImAbsolutePosition) {
            return cursorInLine;
        }
        if (query == Qt::ImTextBeforeCursor) {
            return lineText.left(cursorInLine);
        }
        if (query == Qt::ImTextAfterCursor) {
            return lineText.mid(cursorInLine);
        }
        if (query == Qt::ImCurrentSelection) {
            return QString();
        }
    }
    return QQuickItem::inputMethodQuery(query);
}

std::optional<Cursor> TerminalView::inputMethodCursor() const
{
    const TerminalImeAnchor anchor = m_imeComposition.active() ? m_imeComposition.anchor() : resolveImeAnchor();
    if (!anchor.isValid()) {
        return std::nullopt;
    }
    return anchor.cursor;
}

QRectF TerminalView::compositionCursorRectangle() const
{
    if (!m_imeComposition.active() || !m_imeComposition.anchor().isValid()) {
        return {};
    }
    const Cursor &anchor = m_imeComposition.anchor().cursor;
    const qreal viewportWidth = std::max<qreal>(1.0, std::min(width(), frame().columns * cellWidth()));
    const TerminalSceneGraph::PreeditPlacement placement = TerminalSceneGraph::placePreedit(
        m_imeComposition, m_fontSet.baseFont(), anchor.column * cellWidth(), cellWidth(), viewportWidth);
    const qreal caretWidth =
        std::max<qreal>(1.0 / std::max<qreal>(1.0, m_fontSet.devicePixelRatio()), cellWidth() * 0.12);
    return QRectF(placement.cursorX, anchor.row * cellHeight(), caretWidth, cellHeight());
}

bool TerminalView::reanchorComposition()
{
    if (!m_imeComposition.active()) {
        return false;
    }
    return m_imeComposition.reanchor(resolveImeAnchor(), m_lastSnapshotSequence, m_renderTransportEpoch,
                                     m_scroll.atBottom(), frame().columns, frame().rows);
}

void TerminalView::clearImeComposition(bool resetPlatform)
{
    const bool wasActive = m_imeComposition.active();
    m_imeComposition.clear();
    if (resetPlatform && wasActive && !m_resettingInputMethod && QGuiApplication::inputMethod()) {
        m_resettingInputMethod = true;
        QGuiApplication::inputMethod()->reset();
        m_resettingInputMethod = false;
    }
    if (wasActive) {
        updateCursorAnimation();
        scheduleFrameUpdate();
        update();
        updateInputMethodQueries();
    }
}

void TerminalView::finishImeComposition()
{
    if (!m_imeComposition.active() || m_resettingInputMethod) {
        return;
    }
    if (QGuiApplication::inputMethod()) {
        QGuiApplication::inputMethod()->commit();
    }
    if (m_imeComposition.active()) {
        clearImeComposition(false);
    }
}

void TerminalView::updateInputMethodQueries(Qt::InputMethodQueries queries) const
{
    if (!queries || !hasActiveFocus() || !QGuiApplication::inputMethod()) {
        return;
    }
    QGuiApplication::inputMethod()->update(queries);
}

TerminalView::GridPoint TerminalView::pointAt(const QPointF &position) const
{
    const double top = m_scroll.top();
    const double first = std::floor(top);
    const qreal y = position.y() + (top - first) * cellHeight();
    const int drawnRows = frame().rows + (top > first ? 1 : 0);
    const int row = std::clamp(int(std::floor(y / cellHeight())), 0, std::max(0, drawnRows - 1));
    const int column = std::clamp(int(std::floor(position.x() / cellWidth())), 0, std::max(0, frame().columns - 1));
    return {qint64(first) + row, column};
}

TerminalViewportCell TerminalView::liveCellAt(const QPointF &position) const
{
    const GridPoint point = pointAt(position);
    return {int(std::clamp<qint64>(point.row - m_scroll.liveTop(), 0, std::max(0, frame().rows - 1))), point.column};
}

QString TerminalView::selectedText() const
{
    return m_session && hasSelection() ? m_session->selectedText() : QString();
}

void TerminalView::clearSelection()
{
    if (hasSelection() && ownsRenderConsumer()) m_session->clearSelection(m_renderConsumerToken);
}

void TerminalView::cancelSelectionGesture()
{
    if (!m_selecting) return;
    m_selecting = false;
    if (!ownsRenderConsumer()) return;
    TerminalSelectionEvent release;
    release.kind = TerminalSelectionEvent::Kind::Release;
    release.offset = frame().scrollbar.offset;
    m_session->selectionEvent(m_renderConsumerToken, release);
}

void TerminalView::sendSelectionEvent(TerminalSelectionEvent::Kind kind, QMouseEvent *event)
{
    if (!ownsRenderConsumer()) return;
    const GridPoint point = pointAt(event->position());
    const qint64 offset = frame().scrollbar.offset;
    TerminalSelectionEvent selection;
    selection.kind = kind;
    selection.row = int(point.row - offset);
    selection.column = point.column;
    selection.offset = offset;
    selection.x = event->position().x();
    selection.y = event->position().y() + (m_scroll.top() - double(offset)) * cellHeight();
    selection.timeMs = qint64(event->timestamp());
    selection.repeatIntervalMs = QGuiApplication::styleHints()->mouseDoubleClickInterval();
    selection.rectangle = event->modifiers().testFlag(Qt::AltModifier);
    m_session->selectionEvent(m_renderConsumerToken, selection);
}

bool TerminalView::useLocalMouse(const QInputEvent *event) const
{
    return !ownsRenderConsumer() || TerminalInputRouting::useLocalMouse(m_session->mouseMode(), event);
}

void TerminalView::forwardMouse(QMouseEvent *event, bool pressed)
{
    if (!ownsRenderConsumer()) return;
    const TerminalViewportCell point = liveCellAt(event->position());
    const int modifiers = int(TerminalInputRouting::physicalMouseModifiers(event->modifiers()));
    if (event->button() == Qt::NoButton) {
        m_session->sendMouseMove(point.row, point.column, modifiers);
        return;
    }
    const TerminalMouseButton button = TerminalInputRouting::mouseButton(event->button());
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton
        && event->button() != Qt::MiddleButton) {
        return;
    }
    m_session->sendMouseButton(int(button), pressed, point.row, point.column, modifiers);
}

QString TerminalView::linkAt(const GridPoint &point) const
{
    const Line *line = lineAt(point.row);
    return line ? linkInLine(*line, point.column) : QString();
}

QString TerminalView::linkAtCell(int row, int column) const
{
    return linkAt({drawnRows().firstLine + row, column});
}

void TerminalView::hoverMoveEvent(QHoverEvent *event)
{
    const GridPoint point = pointAt(event->position());
    const Line *line = lineAt(point.row);
    bool hasLink = false;
    if (!line) {
        m_hoverLinkCache.valid = false;
    } else if (m_hoverLinkCache.valid && m_hoverLinkCache.row == point.row && m_hoverLinkCache.column == point.column
               && m_hoverLinkCache.lineId == line->id && m_hoverLinkCache.lineRevision == line->revision
               && m_hoverLinkCache.sceneGeneration == m_sceneGeneration
               && (line->revision != 0 || m_hoverLinkCache.snapshotSequence == m_lastSnapshotSequence)) {
        hasLink = m_hoverLinkCache.hasLink;
    } else {
        hasLink = !linkInLine(*line, point.column).isEmpty();
        m_hoverLinkCache.valid = true;
        m_hoverLinkCache.row = point.row;
        m_hoverLinkCache.column = point.column;
        m_hoverLinkCache.lineId = line->id;
        m_hoverLinkCache.lineRevision = line->revision;
        m_hoverLinkCache.snapshotSequence = m_lastSnapshotSequence;
        m_hoverLinkCache.sceneGeneration = m_sceneGeneration;
        m_hoverLinkCache.hasLink = hasLink;
    }
    const Qt::CursorShape desiredCursor = hasLink ? Qt::PointingHandCursor : Qt::IBeamCursor;
    if (m_hoverCursorShape != desiredCursor) {
        m_hoverCursorShape = desiredCursor;
        setCursor(desiredCursor);
    }
    if (!useLocalMouse(event) && m_session) {
        const TerminalViewportCell livePoint = liveCellAt(event->position());
        m_session->sendMouseMove(livePoint.row, livePoint.column,
                                 int(TerminalInputRouting::physicalMouseModifiers(event->modifiers())));
    }
    event->accept();
}

void TerminalView::focusInEvent(QFocusEvent *event)
{
    QQuickItem::focusInEvent(event);
    if (ownsRenderConsumer()) m_session->setTerminalFocused(true);
    updateInputMethodQueries();
}

void TerminalView::focusOutEvent(QFocusEvent *event)
{
    m_altGrActive = false;
    m_forwardedKeys.clear();
    m_pressedLink.clear();
    cancelSelectionGesture();
    if (ownsRenderConsumer()) m_session->setTerminalFocused(false);
    clearImeComposition(true);
    QQuickItem::focusOutEvent(event);
}

} // namespace span::terminal
