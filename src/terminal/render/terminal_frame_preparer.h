#pragma once

#include "terminal/api/terminal_types.h"
#include "terminal/render/terminal_font_set.h"
#include "terminal/render/terminal_glyph_atlas.h"
#include "terminal/render/terminal_row_geometry.h"

#include <QMutex>
#include <QObject>
#include <QVector>

#include <memory>

namespace span::terminal {

struct TerminalPreparedRow {
    TerminalRowGeometry geometry;
    int glyphCount = 0;
    bool hasBlink = false;
};

struct TerminalPreparedFrame {
    std::shared_ptr<const TerminalFrameSnapshot> snapshot;
    QVector<std::shared_ptr<const TerminalPreparedRow>> rows;
    quint64 styleGeneration = 0;
    qreal cellWidth = 0;
    qreal cellHeight = 0;
    qreal baseline = 0;
    qreal devicePixelRatio = 1;
    int glyphCount = 0;
    bool hasBlink = false;
};

class TerminalFramePreparer final : public QObject {
    Q_OBJECT

public:
    explicit TerminalFramePreparer(QObject *parent = nullptr);
    ~TerminalFramePreparer() override;

    static std::shared_ptr<const TerminalPreparedFrame> prepare(const TerminalPreparedFrame *previous,
                                                                std::shared_ptr<const TerminalFrameSnapshot> snapshot,
                                                                const TerminalRenderStyle &style,
                                                                TerminalGlyphCache *glyphs = nullptr);

    void setStyle(const TerminalRenderStyle &style);
    void submit(std::shared_ptr<const TerminalFrameSnapshot> snapshot);
    std::shared_ptr<const TerminalPreparedFrame> latest() const;
    void reset();

signals:
    void prepared();

private:
    class Worker;
    void scheduleLocked();
    void run();

    Worker *m_worker = nullptr;
    mutable QMutex m_mutex;
    TerminalRenderStyle m_style;
    std::shared_ptr<const TerminalFrameSnapshot> m_pending;
    std::shared_ptr<const TerminalPreparedFrame> m_latest;
    std::shared_ptr<const TerminalPreparedFrame> m_previous;
    TerminalRenderStyle m_workerStyle;
    quint64 m_resetEpoch = 0;
    bool m_reprepare = false;
    bool m_scheduled = false;
};

} // namespace span::terminal
