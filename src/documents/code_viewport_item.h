#pragma once

#include "documents/code_viewport_scene_graph.h"
#include "documents/editor_controller.h"

#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QHash>
#include <QPointer>
#include <QQuickItem>
#include <QTextCharFormat>
#include <QTimer>
#include <QVariantList>
#include <QVector>

#include <memory>

class QTextLayout;

namespace span::graphics {
class GlyphRunCache;
}

class CodeViewportItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QString mode READ mode WRITE setMode NOTIFY modeChanged FINAL)
    Q_PROPERTY(EditorController *controller READ controller WRITE setController NOTIFY controllerChanged FINAL)
    Q_PROPERTY(QVariantList diffLines READ diffLines WRITE setDiffLines NOTIFY diffLinesChanged FINAL)
    Q_PROPERTY(QString openPath READ openPath WRITE setOpenPath NOTIFY openPathChanged FINAL)
    Q_PROPERTY(
        bool interactiveLines READ interactiveLines WRITE setInteractiveLines NOTIFY interactiveLinesChanged FINAL)
    Q_PROPERTY(QFont codeFont READ codeFont WRITE setCodeFont NOTIFY metricsChanged FINAL)
    Q_PROPERTY(
        qreal lineHeightMultiplier READ lineHeightMultiplier WRITE setLineHeightMultiplier NOTIFY metricsChanged FINAL)
    Q_PROPERTY(int tabWidth READ tabWidth WRITE setTabWidth NOTIFY metricsChanged FINAL)
    Q_PROPERTY(
        int maxImplicitHeight READ maxImplicitHeight WRITE setMaxImplicitHeight NOTIFY contentMetricsChanged FINAL)
    Q_PROPERTY(int emptyHeight READ emptyHeight WRITE setEmptyHeight NOTIFY contentMetricsChanged FINAL)
    Q_PROPERTY(bool reduceMotion READ reduceMotion WRITE setReduceMotion NOTIFY reduceMotionChanged FINAL)

    Q_PROPERTY(qreal contentX READ contentX WRITE setContentX NOTIFY contentXChanged FINAL)
    Q_PROPERTY(qreal contentY READ contentY WRITE setContentY NOTIFY contentYChanged FINAL)
    Q_PROPERTY(qreal contentWidth READ contentWidth NOTIFY contentMetricsChanged FINAL)
    Q_PROPERTY(qreal contentHeight READ contentHeight NOTIFY contentMetricsChanged FINAL)
    Q_PROPERTY(qreal lineHeight READ lineHeight NOTIFY contentMetricsChanged FINAL)
    Q_PROPERTY(qreal wheelLineExtent READ lineHeight NOTIFY contentMetricsChanged FINAL)
    Q_PROPERTY(qreal pinnedLeftInset READ pinnedLeftInset NOTIFY contentMetricsChanged FINAL)
    Q_PROPERTY(int visualRowCount READ visualRowCount NOTIFY contentMetricsChanged FINAL)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged FINAL)

    Q_PROPERTY(QColor underlayColor READ underlayColor WRITE setUnderlayColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor textColor READ textColor WRITE setTextColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor gutterTextColor READ gutterTextColor WRITE setGutterTextColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor gutterActiveTextColor READ gutterActiveTextColor WRITE setGutterActiveTextColor NOTIFY
                   colorsChanged FINAL)
    Q_PROPERTY(QColor borderColor READ borderColor WRITE setBorderColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor currentLineColor READ currentLineColor WRITE setCurrentLineColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor selectionColor READ selectionColor WRITE setSelectionColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor cursorColor READ cursorColor WRITE setCursorColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor searchMatchColor READ searchMatchColor WRITE setSearchMatchColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor searchCurrentColor READ searchCurrentColor WRITE setSearchCurrentColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor gitAddedColor READ gitAddedColor WRITE setGitAddedColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor gitModifiedColor READ gitModifiedColor WRITE setGitModifiedColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor gitDeletedColor READ gitDeletedColor WRITE setGitDeletedColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor diffAddTintColor READ diffAddTintColor WRITE setDiffAddTintColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(
        QColor diffDeleteTintColor READ diffDeleteTintColor WRITE setDiffDeleteTintColor NOTIFY colorsChanged FINAL)

public:
    explicit CodeViewportItem(QQuickItem *parent = nullptr);
    ~CodeViewportItem() override;

    QString mode() const { return m_mode; }
    void setMode(const QString &mode);
    EditorController *controller() const { return m_controller; }
    void setController(EditorController *controller);
    QVariantList diffLines() const { return m_diffLines; }
    void setDiffLines(const QVariantList &lines);
    QString openPath() const { return m_openPath; }
    void setOpenPath(const QString &path);
    bool interactiveLines() const { return m_interactiveLines; }
    void setInteractiveLines(bool interactive);
    QFont codeFont() const { return m_codeFont; }
    void setCodeFont(const QFont &font);
    qreal lineHeightMultiplier() const { return m_lineHeightMultiplier; }
    void setLineHeightMultiplier(qreal multiplier);
    int tabWidth() const { return m_tabWidth; }
    void setTabWidth(int width);
    int maxImplicitHeight() const { return m_maxImplicitHeight; }
    void setMaxImplicitHeight(int height);
    int emptyHeight() const { return m_emptyHeight; }
    void setEmptyHeight(int height);
    bool reduceMotion() const { return m_reduceMotion; }
    void setReduceMotion(bool reduce);

    qreal contentX() const { return m_contentX; }
    void setContentX(qreal x);
    qreal contentY() const { return m_contentY; }
    void setContentY(qreal y);
    qreal contentWidth() const { return m_contentWidth; }
    qreal contentHeight() const { return m_contentHeight; }
    qreal lineHeight() const { return m_lineHeight; }
    qreal pinnedLeftInset() const { return m_pinnedLeftInset; }
    int visualRowCount() const;
    bool hasSelection() const;

    QColor underlayColor() const { return m_underlayColor; }
    void setUnderlayColor(const QColor &color);
    QColor textColor() const { return m_textColor; }
    void setTextColor(const QColor &color);
    QColor gutterTextColor() const { return m_gutterTextColor; }
    void setGutterTextColor(const QColor &color);
    QColor gutterActiveTextColor() const { return m_gutterActiveTextColor; }
    void setGutterActiveTextColor(const QColor &color);
    QColor borderColor() const { return m_borderColor; }
    void setBorderColor(const QColor &color);
    QColor currentLineColor() const { return m_currentLineColor; }
    void setCurrentLineColor(const QColor &color);
    QColor selectionColor() const { return m_selectionColor; }
    void setSelectionColor(const QColor &color);
    QColor cursorColor() const { return m_cursorColor; }
    void setCursorColor(const QColor &color);
    QColor searchMatchColor() const { return m_searchMatchColor; }
    void setSearchMatchColor(const QColor &color);
    QColor searchCurrentColor() const { return m_searchCurrentColor; }
    void setSearchCurrentColor(const QColor &color);
    QColor gitAddedColor() const { return m_gitAddedColor; }
    void setGitAddedColor(const QColor &color);
    QColor gitModifiedColor() const { return m_gitModifiedColor; }
    void setGitModifiedColor(const QColor &color);
    QColor gitDeletedColor() const { return m_gitDeletedColor; }
    void setGitDeletedColor(const QColor &color);
    QColor diffAddTintColor() const { return m_diffAddTintColor; }
    void setDiffAddTintColor(const QColor &color);
    QColor diffDeleteTintColor() const { return m_diffDeleteTintColor; }
    void setDiffDeleteTintColor(const QColor &color);

    Q_INVOKABLE void positionAtLine(int oneBasedLine);
    Q_INVOKABLE void ensureCursorVisible();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void cut();
    Q_INVOKABLE void copySelection();
    Q_INVOKABLE void pasteClipboard();
    Q_INVOKABLE void selectAll();

    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

signals:
    void modeChanged();
    void controllerChanged();
    void diffLinesChanged();
    void openPathChanged();
    void interactiveLinesChanged();
    void metricsChanged();
    void contentMetricsChanged();
    void contentXChanged();
    void contentYChanged();
    void reduceMotionChanged();
    void colorsChanged();
    void selectionChanged();
    void lineActivated(const QString &path, int line, int column);
    void contextMenuRequested(qreal x, qreal y);

protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseUngrabEvent() override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    void updatePolish() override;
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    enum DirtyFlag : quint32 {
        DirtyNone = 0,
        DirtyCursor = 1u << 0,
        DirtyScroll = 1u << 1,
        DirtyRows = 1u << 2,
        DirtyChrome = 1u << 3,
        DirtyCache = 1u << 4,
    };

    struct UnifiedRow {
        QString kind;
        int oldLine = 0;
        int newLine = 0;
        QString text;
    };

    struct SplitRow {
        int oldLine = 0;
        int newLine = 0;
        QString oldText;
        QString newText;
        bool oldChanged = false;
        bool newChanged = false;
    };

    struct DiffHit {
        int row = 0;
        int col = 0;
        int side = 0;
    };

    struct CachedLine;
    struct PreparedTextRow;

    struct GutterDigitGlyph {
        QRectF quad;
        QRectF texels;
        qreal advance = 0.0;
        bool field = false;
        bool color = false;
        bool valid = false;
    };

    struct GutterDigitSet {
        std::shared_ptr<const span::graphics::GlyphAtlas> atlas;
        GutterDigitGlyph digits[10];
    };

    void scheduleRepaint(quint32 flags);
    void rebuildDiffRows();
    void updateMetrics();
    void recomputeContentBounds();
    void clampScroll();
    void invalidateLayoutCache();
    std::shared_ptr<CachedLine> cachedLine(int row, int side, const QString &text) const;
    std::shared_ptr<CachedLine> cachedLineSlice(int row, int side, const QString &fullText, int sliceStart,
                                                int sliceEnd) const;
    std::shared_ptr<QTextLayout> layoutForLine(int row, int side, const QString &text) const;
    const PreparedTextRow &preparedCodeRow(int row, int side, const QString &text, const QColor &color,
                                           qreal textTopOffset, int sliceStart = 0, int sliceEnd = -1);
    const GutterDigitSet &ensureGutterDigits(bool active);
    void appendGutterNumber(span::graphics::GlyphBatch &batch, int lineNumber, bool active, const QColor &color,
                            qreal rightEdge, qreal baselineY, qreal dpr);
    qreal caretXForEditorLine(int row, const QString &lineStr, int colIndex, qreal viewLeftX, qreal viewRightX) const;
    void prepareEditorScene(qreal dpr, qreal hairline, bool rebuildRows, bool rebuildChrome, bool updateCursor);
    void prepareUnifiedDiffScene(qreal dpr, qreal hairline, bool rebuildRows, bool rebuildChrome);
    void prepareSplitDiffScene(qreal dpr, qreal hairline, bool rebuildRows, bool rebuildChrome);
    void updateEditorCursor(qreal dpr, qreal scrollY, qreal codeScrollX, int firstRow, int lastRow);
    void buildGutterChrome(CodeViewportLayerData &layer, qreal seamX, qreal height, qreal hairline,
                           const std::shared_ptr<const span::graphics::GlyphAtlas> &atlas);
    int effectiveTabWidth() const;
    qreal topPadding() const;
    qreal bottomPadding() const;
    qreal codeLeftPadding() const;
    qreal codeRightPadding() const;
    qreal gutterWidthForMode() const;
    int editorOffsetAtPoint(const QPointF &pos) const;
    DiffHit diffHitAtPoint(const QPointF &pos, int lockedSide = -1) const;
    QString selectedDiffText() const;
    bool hasDiffSelection() const;
    void clearDiffSelection();
    bool clearPreedit();
    void syncInputMethodState();
    void resetCursorBlink();
    void syncBlinkTimer();
    void resetPointerInteraction();
    void stepAutoScroll();

    QString m_mode = QStringLiteral("editor");
    QPointer<EditorController> m_controller;
    QVariantList m_diffLines;
    QVector<UnifiedRow> m_unifiedRows;
    QVector<SplitRow> m_splitRows;
    int m_diffMaxColumns = 0;
    int m_diffMaxLineNumber = 1;
    QString m_openPath;
    bool m_interactiveLines = false;

    QFont m_codeFont;
    QFont m_normalGutterFont;
    QFont m_activeGutterFont;
    qreal m_lineHeightMultiplier = 1.5;
    int m_tabWidth = 4;
    int m_maxImplicitHeight = 280;
    int m_emptyHeight = 48;
    bool m_reduceMotion = false;

    qreal m_lineHeight = 22.0;
    qreal m_fontHeight = 16.0;
    qreal m_codeAscent = 13.0;
    qreal m_spaceAdvance = 7.8;
    qreal m_digitAdvance = 7.8;
    qreal m_pinnedLeftInset = 54.0;
    qreal m_contentX = 0.0;
    qreal m_contentY = 0.0;
    qreal m_contentWidth = 0.0;
    qreal m_contentHeight = 0.0;

    QColor m_underlayColor = QColor(QStringLiteral("#131211"));
    QColor m_textColor = QColor(QStringLiteral("#ebe7df"));
    QColor m_gutterTextColor = QColor(QStringLiteral("#7a756d"));
    QColor m_gutterActiveTextColor = QColor(QStringLiteral("#ebe7df"));
    QColor m_borderColor = QColor(235, 231, 223, 44);
    QColor m_currentLineColor = QColor(235, 231, 223, 14);
    QColor m_selectionColor = QColor(147, 165, 216, 72);
    QColor m_cursorColor = QColor(QStringLiteral("#d86575"));
    QColor m_searchMatchColor = QColor(220, 164, 94, 72);
    QColor m_searchCurrentColor = QColor(220, 164, 94, 150);
    QColor m_gitAddedColor = QColor(QStringLiteral("#70c79a"));
    QColor m_gitModifiedColor = QColor(QStringLiteral("#78a9e6"));
    QColor m_gitDeletedColor = QColor(QStringLiteral("#f0838f"));
    QColor m_diffAddTintColor = QColor(112, 199, 154, 42);
    QColor m_diffDeleteTintColor = QColor(240, 131, 143, 42);

    mutable QHash<quint64, std::shared_ptr<CachedLine>> m_layoutCache;
    std::shared_ptr<span::graphics::GlyphRunCache> m_glyphCache;
    QHash<quint64, PreparedTextRow> m_preparedCodeRows;
    mutable quint64 m_cacheUseTick = 0;
    quint64 m_layoutConfigEpoch = 1;
    GutterDigitSet m_gutterDigits[2];

    CodeViewportSceneState m_sceneState;
    quint64 m_layerRevision = 1;
    quint32 m_dirty = DirtyRows | DirtyChrome | DirtyCursor;
    qreal m_preparedDpr = 0.0;
    int m_builtFirstRow = -1;
    int m_builtLastRow = -1;
    int m_builtCursorLine = -1;
    bool m_builtHasSelection = false;
    bool m_builtHasLongLine = false;
    qreal m_builtViewLeftX = 0.0;
    qreal m_builtViewRightX = 0.0;
    bool m_builtGutterShadow = false;
    bool m_preparedValid = false;
    int m_lastReportedRowCount = -1;
    qreal m_lastReportedLineHeight = 0.0;

    bool m_dragging = false;
    bool m_gutterDragging = false;
    int m_gutterAnchorLine = 1;
    QPointF m_pressPos;
    QPointF m_lastDragPos;
    QElapsedTimer m_multiClickTimer;
    QPointF m_lastClickPos;
    int m_clickCount = 0;
    QTimer m_autoScrollTimer;

    bool m_diffPressActive = false;
    bool m_diffDragged = false;
    int m_diffSelectionSide = 0;
    int m_diffAnchorRow = -1;
    int m_diffAnchorCol = 0;
    int m_diffCursorRow = -1;
    int m_diffCursorCol = 0;

    struct PreeditFormat {
        int start = 0;
        int length = 0;
        QTextCharFormat format;
    };

    QString m_preeditText;
    QVector<PreeditFormat> m_preeditFormats;
    int m_preeditCursorPos = 0;
    bool m_preeditCursorVisible = true;
    QColor m_preeditCursorColor;

    QTimer m_blinkTimer;
    QElapsedTimer m_lastInputTimer;
    bool m_cursorVisible = true;
    QMetaObject::Connection m_windowActiveConnection;
};
