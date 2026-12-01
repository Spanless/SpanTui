#include "terminal/render/terminal_frame_preparer.h"

#include "terminal/render/terminal_drawn_glyphs.h"

#include <QHash>
#include <QMetaObject>
#include <QMutexLocker>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace span::terminal {

namespace {

bool nearlyEqual(qreal left, qreal right) {
    return std::abs(left - right) <= 0.0001;
}

QVector<TerminalGlyphCell> collectGlyphCells(const QVector<Line> &lines, const QVector<qsizetype> &batchRows,
                                             const TerminalFontSet &fonts)
{
    QVector<TerminalGlyphCell> cells;
    const qreal cellWidth = fonts.cellWidth();
    const qreal cellHeight = fonts.cellHeight();
    const qreal ratio = fonts.devicePixelRatio();

    QFont styleFonts[8];
    bool styleFontReady[8] = {};
    const auto fontFor = [&](const CellStyle &style) -> const QFont & {
        const int key = (style.bold() ? 1 : 0) | (style.italic() ? 2 : 0) | (style.strike() ? 4 : 0);
        if (!styleFontReady[key]) {
            styleFonts[key] = fonts.fontForStyle(style);
            styleFontReady[key] = true;
        }
        return styleFonts[key];
    };

    for (const qsizetype rowIndex : batchRows) {
        const Line &line = lines.at(rowIndex);
        for (int column = 0; column < line.cells.size(); ++column) {
            const Cell &cell = line.cells.at(column);
            if (cell.continuation() || cell.isEmptyText() || cell.style.conceal()) {
                continue;
            }
            const QString cellText = line.cellText(column);
            if (TerminalBoxDrawing::supports(cellText) || TerminalBlockElements::supports(cellText)
                || TerminalBraille::supports(cellText)) {
                continue;
            }
            const int span = std::max(1, cell.width());
            const qreal spanWidth = TerminalGlyphGeometry::snap(span * cellWidth, ratio);
            cells.push_back({TerminalFontSet::drawableText(cellText), fontFor(cell.style),
                             QRectF(0, 0, spanWidth, cellHeight), span});
        }
    }
    return cells;
}

struct RowKey {
    TerminalRowId id;
    quint64 revision = 0;

    bool operator==(const RowKey &other) const { return id == other.id && revision == other.revision; }
};

size_t qHash(const RowKey &key, size_t seed = 0) noexcept
{
    return qHashMulti(seed, key.id, key.revision);
}

struct PreparationThread {
    QThread thread;

    PreparationThread()
    {
        thread.setObjectName(QStringLiteral("TerminalPrepare"));
        thread.start();
    }
    ~PreparationThread()
    {
        thread.quit();
        thread.wait();
    }
};

QThread *preparationThread()
{
    static PreparationThread shared;
    return &shared.thread;
}

} // namespace

// Lives and dies on preparation thread (QRawFont affinity); outlives preparer so checks owner.
class TerminalFramePreparer::Worker final : public QObject {
public:
    ~Worker() override { glyphs.reset(); }

    std::shared_ptr<TerminalGlyphCache> glyphs;
    std::mutex ownerMutex;
    TerminalFramePreparer *owner = nullptr;
};

TerminalFramePreparer::TerminalFramePreparer(QObject *parent) : QObject(parent)
{
    m_worker = new Worker;
    m_worker->owner = this;
    m_worker->moveToThread(preparationThread());
}

TerminalFramePreparer::~TerminalFramePreparer() {
    if (!m_worker) return;
    {
        std::lock_guard lock(m_worker->ownerMutex);
        m_worker->owner = nullptr;
    }
    m_worker->deleteLater();
}

std::shared_ptr<const TerminalPreparedFrame>
TerminalFramePreparer::prepare(const TerminalPreparedFrame *previous,
                               std::shared_ptr<const TerminalFrameSnapshot> snapshot, const TerminalRenderStyle &style,
                               TerminalGlyphCache *glyphs)
{
    auto frame = std::make_shared<TerminalPreparedFrame>();
    if (!snapshot) return frame;
    TerminalGlyphCache ownGlyphs;
    if (!glyphs) glyphs = &ownGlyphs;
    glyphs->setFonts(style.fonts);
    frame->snapshot = std::move(snapshot);
    frame->styleGeneration = style.generation;
    frame->cellWidth = style.fonts.cellWidth();
    frame->cellHeight = style.fonts.cellHeight();
    frame->baseline = style.fonts.baseline();
    frame->devicePixelRatio = style.fonts.devicePixelRatio();

    const TerminalFrameSnapshot &current = *frame->snapshot;
    const QVector<Line> &lines = current.frame.lines;
    const TerminalFrameSnapshot *before = previous && previous->snapshot ? previous->snapshot.get() : nullptr;
    QHash<RowKey, std::shared_ptr<const TerminalPreparedRow>> reusable;
    if (before && previous->styleGeneration == style.generation && nearlyEqual(previous->baseline, frame->baseline)
        && before->transportEpoch == current.transportEpoch && before->frame.columns == current.frame.columns) {
        const qsizetype count = std::min(before->frame.lines.size(), previous->rows.size());
        reusable.reserve(count);
        for (qsizetype index = 0; index < count; ++index) {
            const Line &line = before->frame.lines.at(index);
            const auto &row = previous->rows.at(index);
            // Rebuild rows from a replaced atlas so they don't keep the old atlas alive.
            if (line.id.isNull() || !row || row->geometry.atlas != glyphs->atlas()) continue;
            reusable.insert({line.id, line.revision}, row);
        }
    }

    frame->rows.resize(lines.size());
    QVector<qsizetype> batchRows;
    for (qsizetype index = 0; index < lines.size(); ++index) {
        const Line &line = lines.at(index);
        const auto found = line.id.isNull() ? reusable.cend() : reusable.constFind({line.id, line.revision});
        if (found != reusable.cend()) {
            frame->rows[index] = *found;
        } else {
            batchRows.push_back(index);
        }
    }

    if (batchRows.size() >= 2) {
        glyphs->load(collectGlyphCells(lines, batchRows, style.fonts));
    }

    for (const qsizetype rowIndex : std::as_const(batchRows)) {
        auto row = std::make_shared<TerminalPreparedRow>();
        const Line &line = lines.at(rowIndex);
        row->geometry = TerminalRowGeometryBuilder::build(line, style, *glyphs, &row->glyphCount);
        row->hasBlink = line.hasBlink;
        frame->rows[rowIndex] = std::move(row);
    }

    for (const auto &row : std::as_const(frame->rows)) {
        frame->glyphCount += row->glyphCount;
        frame->hasBlink = frame->hasBlink || row->hasBlink;
    }
    return frame;
}

void TerminalFramePreparer::setStyle(const TerminalRenderStyle &style) {
    QMutexLocker lock(&m_mutex);
    if (m_style.generation == style.generation) return;
    m_style = style;
    m_reprepare = true;
    if (m_pending || m_previous) scheduleLocked();
}

void TerminalFramePreparer::submit(std::shared_ptr<const TerminalFrameSnapshot> snapshot) {
    if (!snapshot) return;
    QMutexLocker lock(&m_mutex);
    m_pending = std::move(snapshot);
    scheduleLocked();
}

std::shared_ptr<const TerminalPreparedFrame> TerminalFramePreparer::latest() const {
    QMutexLocker lock(&m_mutex);
    return m_latest;
}

void TerminalFramePreparer::reset() {
    QMutexLocker lock(&m_mutex);
    ++m_resetEpoch;
    m_pending.reset();
    m_latest.reset();
    m_previous.reset();
    m_reprepare = false;
}

void TerminalFramePreparer::scheduleLocked() {
    if (m_scheduled || !m_worker) return;
    m_scheduled = true;
    Worker *worker = m_worker;
    QMetaObject::invokeMethod(
        worker,
        [worker]() {
            std::lock_guard lock(worker->ownerMutex);
            if (worker->owner) worker->owner->run();
        },
        Qt::QueuedConnection);
}

void TerminalFramePreparer::run() {
    for (;;) {
        std::shared_ptr<const TerminalFrameSnapshot> snapshot;
        std::shared_ptr<const TerminalPreparedFrame> previous;
        TerminalRenderStyle style;
        quint64 epoch = 0;
        {
            QMutexLocker lock(&m_mutex);
            snapshot = std::move(m_pending);
            m_pending.reset();
            if (!snapshot && m_reprepare && m_previous) snapshot = m_previous->snapshot;
            m_reprepare = false;
            if (!snapshot) {
                m_scheduled = false;
                return;
            }
            previous = m_previous;
            if (m_workerStyle.generation != m_style.generation) style = m_style;
            epoch = m_resetEpoch;
        }
        if (style.generation != 0) {
            style.fonts.isolate();
            m_workerStyle = std::move(style);
            m_worker->glyphs = TerminalGlyphCache::acquire(m_workerStyle.fonts);
        } else if (!m_worker->glyphs) {
            m_worker->glyphs = TerminalGlyphCache::acquire(m_workerStyle.fonts);
        }
        std::shared_ptr<const TerminalPreparedFrame> result =
            prepare(previous.get(), std::move(snapshot), m_workerStyle, m_worker->glyphs.get());
        {
            QMutexLocker lock(&m_mutex);
            if (epoch != m_resetEpoch) continue;
            m_previous = result;
            m_latest = std::move(result);
        }
        emit prepared();
    }
}

} // namespace span::terminal
