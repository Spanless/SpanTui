#include "documents/code_viewport_item.h"
#include "documents/editor_controller.h"
#include "graphics/distance_field_rasterizer.h"
#include "graphics/font_fallback.h"
#include "graphics/glyph_atlas.h"
#include "graphics/glyph_material.h"
#include "graphics/glyph_run_cache.h"
#include "graphics/scene_graph_mesh.h"
#include "graphics/unicode_text.h"

#include <QColor>
#include <QCoreApplication>
#include <QFont>
#include <QFontDatabase>
#include <QGlyphRun>
#include <QImage>
#include <QInputMethodEvent>
#include <QMouseEvent>
#include <QSGGeometryNode>
#include <QSGNode>
#include <QSignalSpy>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QTest>
#include <QThread>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <memory>

using span::graphics::ColoredMeshNode;
using span::graphics::DistanceFieldRasterizer;
using span::graphics::FontFallback;
using span::graphics::GlyphAtlas;
using span::graphics::GlyphBatchRasterizer;
using span::graphics::GlyphMaterialPool;
using span::graphics::GlyphMeshNode;
using span::graphics::GlyphMetrics;
using span::graphics::GlyphRaster;
using span::graphics::GlyphRunCache;
using span::graphics::GlyphVertex;

class CodeViewportTest final : public QObject {
    Q_OBJECT

private slots:
    void glyphAtlasTracksIncrementalUploadsAndCopies();
    void glyphRunCacheRasterizesDistanceFieldAndSoftwareFallbackClips();
    void codeViewportSupportsEditorAndDiffModes();
    void fontFallbackFiltersBitmapFontsAndSanitizesUnrenderableCodepoints();
    void unicodeHelpersMeasureWidthsBiDiSpansAndGraphemes();
    void codeViewportTracksImePreeditCursorAndCommitsText();
    void codeViewportWindowsLongLinesAndAvoidsSpuriousMetricSignals();
    void codeViewportDoubleClickSelectsWordWithoutJumpingToNextLine();
    void rasterizerColorDetectionFormatConversionAndShiftClickSelection();
    void sceneGraphMeshesDetachEmptyNodesAndTrackMaterials();
};

void CodeViewportTest::glyphAtlasTracksIncrementalUploadsAndCopies()
{
    GlyphAtlas atlas(64, 32);
    quint64 revision = 0;
    const QVector<GlyphAtlas::Upload> initial = atlas.takeUploads(GlyphAtlas::Page::Mask, revision);
    QCOMPARE(initial.size(), 1);
    QVERIFY(revision > 0);
    QVERIFY(atlas.takeUploads(GlyphAtlas::Page::Mask, revision).isEmpty());

    QImage glyph(8, 10, QImage::Format_Alpha8);
    glyph.fill(0x9a);
    const std::optional<QPoint> pos = atlas.insert(GlyphAtlas::Page::Mask, glyph);
    QVERIFY(pos.has_value());

    const QVector<GlyphAtlas::Upload> incremental = atlas.takeUploads(GlyphAtlas::Page::Mask, revision);
    QCOMPARE(incremental.size(), 1);
    const QPoint expectedOrigin(std::max(0, pos->x() - 1), std::max(0, pos->y() - 1));
    QCOMPARE(incremental.constFirst().position, expectedOrigin);
    QCOMPARE(
        incremental.constFirst().image.size(),
        QSize(pos->x() + glyph.width() - expectedOrigin.x() + 1, pos->y() + glyph.height() - expectedOrigin.y() + 1));
    QCOMPARE(incremental.constFirst().image.constScanLine(0)[0], uchar(0));
    QVERIFY(atlas.takeUploads(GlyphAtlas::Page::Mask, revision).isEmpty());

    const QImage roundTrip = atlas.copy(GlyphAtlas::Page::Mask, QRect(*pos, glyph.size()));
    QCOMPARE(roundTrip.size(), glyph.size());
    QCOMPARE(roundTrip.constScanLine(0)[0], uchar(0x9a));
}

void CodeViewportTest::glyphRunCacheRasterizesDistanceFieldAndSoftwareFallbackClips()
{
    GlyphRunCache cache(1.5);
    QFont font;
    font.setPixelSize(14);
    QTextLayout layout(QStringLiteral("A"), font);
    layout.beginLayout();
    layout.createLine();
    layout.endLayout();

    const QList<QGlyphRun> runs = layout.glyphRuns();
    QVERIFY(!runs.isEmpty());
    const QRawFont raw = runs.constFirst().rawFont();
    const quint32 glyphIndex = runs.constFirst().glyphIndexes().constFirst();

    const GlyphMetrics first = cache.glyph(raw, glyphIndex);
    QVERIFY(!first.texels.isNull());
    QVERIFY(!first.quad.isEmpty());
    QVERIFY(first.field);

    quint64 revision = 0;
    QVERIFY(!cache.atlas()->takeUploads(GlyphAtlas::Page::Mask, revision).isEmpty());

    const GlyphMetrics second = cache.glyph(raw, glyphIndex);
    QCOMPARE(second.texels, first.texels);
    QCOMPARE(second.quad, first.quad);
    QVERIFY(cache.atlas()->takeUploads(GlyphAtlas::Page::Mask, revision).isEmpty());

    const qreal scale = 1.0 / cache.atlas()->size(GlyphAtlas::Page::Mask);
    const QRectF quad = first.quad.translated(QPointF(10.0, 20.0));
    const float u0 = float(first.texels.left() * scale);
    const float v0 = float(first.texels.top() * scale);
    const float u1 = float(first.texels.right() * scale);
    const float v1 = float(first.texels.bottom() * scale);
    const QVector<GlyphVertex> vertices{
        {float(quad.left()), float(quad.top()), u0, v0, 255, 255, 255, 255, 255, 0, 0, 0},
        {float(quad.right()), float(quad.top()), u1, v0, 255, 255, 255, 255, 255, 0, 0, 0},
        {float(quad.left()), float(quad.bottom()), u0, v1, 255, 255, 255, 255, 255, 0, 0, 0},
        {float(quad.right()), float(quad.bottom()), u1, v1, 255, 255, 255, 255, 255, 0, 0, 0},
    };
    const QVector<quint32> indices{0, 1, 2, 2, 1, 3};

    GlyphBatchRasterizer rasterizer(cache.atlas());
    QRectF bounds;
    const QImage rendered = rasterizer.paint(vertices, indices, 1.5, &bounds, true, QRectF(0.0, 0.0, 64.0, 64.0));
    QVERIFY(!rendered.isNull());
    QVERIFY(!bounds.isEmpty());

    QRectF clippedBounds;
    const QImage clippedOut =
        rasterizer.paint(vertices, indices, 1.5, &clippedBounds, true, QRectF(200.0, 200.0, 32.0, 32.0));
    QVERIFY(clippedOut.isNull());
}

void CodeViewportTest::codeViewportSupportsEditorAndDiffModes()
{
    EditorController controller;
    controller.setText(QStringLiteral("alpha line\n\tbeta line\ngamma line\n"));

    CodeViewportItem viewport;
    viewport.setSize(QSizeF(640.0, 320.0));
    viewport.setController(&controller);
    QCOMPARE(viewport.visualRowCount(), 4);
    QVERIFY(viewport.contentHeight() > 0.0);
    QVERIFY(viewport.pinnedLeftInset() > 0.0);
    QCOMPARE(viewport.inputMethodQuery(Qt::ImEnabled).toBool(), true);

    viewport.positionAtLine(2);
    QCOMPARE(controller.cursorLine(), 2);
    QVERIFY(viewport.inputMethodQuery(Qt::ImCursorRectangle).toRectF().height() > 0.0);

    viewport.selectAll();
    QVERIFY(viewport.hasSelection());

    const QVariantList diff{
        QVariantMap{{QStringLiteral("kind"), QStringLiteral("context")},
                    {QStringLiteral("oldLine"), 1},
                    {QStringLiteral("newLine"), 1},
                    {QStringLiteral("oldText"), QStringLiteral("same")},
                    {QStringLiteral("newText"), QStringLiteral("same")}},
        QVariantMap{{QStringLiteral("kind"), QStringLiteral("delete")},
                    {QStringLiteral("oldLine"), 2},
                    {QStringLiteral("newLine"), 0},
                    {QStringLiteral("oldText"), QStringLiteral("before")},
                    {QStringLiteral("newText"), QString()}},
        QVariantMap{{QStringLiteral("kind"), QStringLiteral("add")},
                    {QStringLiteral("oldLine"), 0},
                    {QStringLiteral("newLine"), 2},
                    {QStringLiteral("oldText"), QString()},
                    {QStringLiteral("newText"), QStringLiteral("after")}},
    };

    viewport.setMode(QStringLiteral("unified"));
    viewport.setDiffLines(diff);
    QCOMPARE(viewport.visualRowCount(), 3);
    QCOMPARE(viewport.inputMethodQuery(Qt::ImEnabled).toBool(), false);
    viewport.selectAll();
    QVERIFY(viewport.hasSelection());

    viewport.setMode(QStringLiteral("split"));
    QCOMPARE(viewport.visualRowCount(), 2);
}

void CodeViewportTest::fontFallbackFiltersBitmapFontsAndSanitizesUnrenderableCodepoints()
{
    QVERIFY(FontFallback::isLegacyBitmapFamily(QStringLiteral("GB18030 Bitmap")));
    QVERIFY(FontFallback::isLegacyBitmapFamily(QStringLiteral("Roman")));
    QVERIFY(!FontFallback::isLegacyBitmapFamily(QStringLiteral("Segoe UI")));

    const QStringList all = FontFallback::availableFamilies(false);
    QVERIFY(!all.isEmpty());
    QVERIFY(!all.contains(QStringLiteral("Span Symbols"), Qt::CaseInsensitive));
    QVERIFY(!all.contains(QStringLiteral("Fixedsys"), Qt::CaseInsensitive));

    const QStringList mono = FontFallback::resolveFamilies(
        FontFallback::Role::Monospace, {QStringLiteral("Nonexistent Font 12345")}, QStringLiteral("ja_JP"));
    QVERIFY(!mono.isEmpty());
    const QStringList ui = FontFallback::resolveFamilies(FontFallback::Role::Ui, {}, QStringLiteral("zh_TW"));
    QVERIFY(!ui.isEmpty());

    QCOMPARE(FontFallback::sanitizeDrawableText(QStringLiteral("plain ASCII 123")), QStringLiteral("plain ASCII 123"));
    QCOMPARE(FontFallback::sanitizeDrawableText(QStringLiteral("\u4E2D\u6587")), QStringLiteral("\u4E2D\u6587"));
    QCOMPARE(FontFallback::sanitizeDrawableText(QStringLiteral("ok\U0010FFFE!")), QStringLiteral("ok\uFFFD!"));

    class ProbeWorkerThread final : public QThread {
    public:
        QString result;
        void run() override
        {
            result = FontFallback::sanitizeDrawableText(QStringLiteral("\u4E2D\u6587\u5B57\U0010FFFE!"));
        }
    };
    ProbeWorkerThread worker;
    worker.start();
    QVERIFY(worker.wait(5000));
    QCOMPARE(worker.result, QStringLiteral("\u4E2D\u6587\u5B57\uFFFD!"));
}

void CodeViewportTest::unicodeHelpersMeasureWidthsBiDiSpansAndGraphemes()
{
    using namespace span::graphics::unicode;

    QCOMPARE(displayColumns(QStringLiteral("abc"), 4), 3);
    QCOMPARE(displayColumns(QStringLiteral("\u4E2D\u6587"), 4), 4);
    QCOMPARE(displayColumns(QStringLiteral("a\t\u4E2D"), 4), 6);
    QCOMPARE(displayColumns(QStringLiteral("e\u0301"), 4), 1);
    QCOMPARE(displayColumns(QStringLiteral("\U0001F680"), 4), 2);

    QVERIFY(!containsRtl(QStringLiteral("hello \u4E2D\u6587")));
    QVERIFY(containsRtl(QStringLiteral("hi \u0645\u0631\u062D\u0628\u0627 ok")));
    QVERIFY(containsRtl(QStringLiteral("\u05E9\u05DC\u05D5\u05DD")));

    const QString emojiText = QStringLiteral("a\U0001F680b");
    QCOMPARE(nextGraphemeOffset(emojiText, 1), 3);
    QCOMPARE(previousGraphemeOffset(emojiText, 3), 1);
    QCOMPARE(clampSurrogateBoundary(emojiText, 2), 3);
    QCOMPARE(clampSurrogateBoundary(emojiText, 1), 1);

    const QString accentText = QStringLiteral("ae\u0301b");
    QCOMPARE(nextGraphemeOffset(accentText, 1), 3);
    QCOMPARE(previousGraphemeOffset(accentText, 3), 1);

    QFont font;
    font.setPixelSize(14);
    const QString mixed = QStringLiteral("hi \u0645\u0631\u062D\u0628\u0627 ok");
    QTextLayout rtlLayout(mixed, font);
    rtlLayout.beginLayout();
    rtlLayout.createLine();
    rtlLayout.endLayout();
    const auto rtlSpans = visualSelectionSpans(rtlLayout.lineAt(0), mixed, 1, 9);
    QVERIFY(!rtlSpans.isEmpty());
    QVERIFY(rtlSpans.first().second > rtlSpans.first().first);

    const QString ltr = QStringLiteral("hello");
    QTextLayout ltrLayout(ltr, font);
    ltrLayout.beginLayout();
    ltrLayout.createLine();
    ltrLayout.endLayout();
    const auto ltrSpans = visualSelectionSpans(ltrLayout.lineAt(0), ltr, 1, 4);
    QCOMPARE(ltrSpans.size(), 1);
    QVERIFY(ltrSpans.first().second > ltrSpans.first().first);

    const QString prefix = QStringLiteral("prefix ").repeated(40);
    const QString middle =
        QStringLiteral("\u0645\u0631\u062D\u0628\u0627 e\u0301 \U0001F680 \u05E9\u05DC\u05D5\u05DD ");
    const QString longMixed = prefix + middle + QStringLiteral("suffix ").repeated(40);
    QTextLayout longLayout(longMixed, font);
    longLayout.beginLayout();
    longLayout.createLine();
    longLayout.endLayout();
    const int arabicStart = int(prefix.size());
    const auto arabicOnly = visualSelectionSpans(longLayout.lineAt(0), longMixed, arabicStart, arabicStart + 5);
    QCOMPARE(arabicOnly.size(), 1);
    QVERIFY(arabicOnly.first().second > arabicOnly.first().first);
    const auto mixedSlice =
        visualSelectionSpans(longLayout.lineAt(0), longMixed, arabicStart - 4, arabicStart + int(middle.size()) + 4);
    QVERIFY(!mixedSlice.isEmpty());
    QVERIFY(mixedSlice.first().second > mixedSlice.first().first);
    QVERIFY(mixedSlice.last().second > mixedSlice.last().first);
    const auto midGrapheme = visualSelectionSpans(longLayout.lineAt(0), longMixed, arabicStart, arabicStart + 7);
    QVERIFY(!midGrapheme.isEmpty());
    QVERIFY(midGrapheme.first().second > midGrapheme.first().first);
}

void CodeViewportTest::codeViewportTracksImePreeditCursorAndCommitsText()
{
    EditorController controller;
    controller.setText(QStringLiteral("hello "));
    controller.setCursorOffset(6, false);

    CodeViewportItem viewport;
    viewport.setSize(QSizeF(640.0, 240.0));
    viewport.setController(&controller);
    const QRectF beforeRect = viewport.inputMethodQuery(Qt::ImCursorRectangle).toRectF();

    QTextCharFormat clauseFormat;
    clauseFormat.setBackground(QColor(QStringLiteral("#334455")));
    const QList<QInputMethodEvent::Attribute> attrs{
        {QInputMethodEvent::TextFormat, 0, 5, QVariant::fromValue(QTextFormat(clauseFormat))},
        {QInputMethodEvent::Cursor, 5, 1, QVariant::fromValue(QColor(Qt::white))},
    };
    QInputMethodEvent preeditEvent(QStringLiteral("nihao"), attrs);
    QCoreApplication::sendEvent(&viewport, &preeditEvent);

    const QRectF duringRect = viewport.inputMethodQuery(Qt::ImCursorRectangle).toRectF();
    QVERIFY(duringRect.x() > beforeRect.x());
    QCOMPARE(controller.text(), QStringLiteral("hello "));

    QInputMethodEvent commitEvent;
    commitEvent.setCommitString(QStringLiteral("\u4F60\u597D"));
    QCoreApplication::sendEvent(&viewport, &commitEvent);

    QCOMPARE(controller.text(), QStringLiteral("hello \u4F60\u597D"));
    QVERIFY(viewport.inputMethodQuery(Qt::ImCursorRectangle).toRectF().x() > beforeRect.x());

    QInputMethodEvent stalePreedit(QStringLiteral("abc"), {});
    QCoreApplication::sendEvent(&viewport, &stalePreedit);
    viewport.setMode(QStringLiteral("unified"));
    QVERIFY(!viewport.flags().testFlag(QQuickItem::ItemAcceptsInputMethod));
    viewport.setMode(QStringLiteral("editor"));
    QVERIFY(viewport.flags().testFlag(QQuickItem::ItemAcceptsInputMethod));
}

void CodeViewportTest::codeViewportWindowsLongLinesAndAvoidsSpuriousMetricSignals()
{
    QString longLine(10000, QLatin1Char('a'));
    longLine.replace(5000, 6, QStringLiteral("MARKER"));
    EditorController controller;
    controller.setText(longLine + QStringLiteral("\nshort line\n"));

    CodeViewportItem viewport;
    viewport.setCodeFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    viewport.setSize(QSizeF(640.0, 240.0));
    viewport.setController(&controller);
    QCOMPARE(viewport.visualRowCount(), 3);
    QVERIFY(viewport.contentWidth() > viewport.width());

    QSignalSpy metricsSpy(&viewport, &CodeViewportItem::contentMetricsChanged);
    controller.setCursorPosition(1, 5001, false);
    viewport.ensureCursorVisible();
    QVERIFY(viewport.contentX() > 0.0);
    const QRectF cursorRect = viewport.inputMethodQuery(Qt::ImCursorRectangle).toRectF();
    QVERIFY(cursorRect.x() >= viewport.pinnedLeftInset());
    QVERIFY(cursorRect.x() <= viewport.width());

    controller.setCursorPosition(1, 5004, false);
    QCOMPARE(metricsSpy.count(), 0);

    controller.setSelection(5000, 5006);
    QVERIFY(viewport.hasSelection());
    QCOMPARE(controller.selectedText(), QStringLiteral("MARKER"));

    // Verify long-line ensureCursorVisible() also converges with a proportional font.
    viewport.setCodeFont(QFontDatabase::systemFont(QFontDatabase::GeneralFont));
    viewport.setContentX(0.0);
    controller.setCursorPosition(1, 5001, false);
    viewport.ensureCursorVisible();
    const QRectF propRect = viewport.inputMethodQuery(Qt::ImCursorRectangle).toRectF();
    QVERIFY(propRect.x() >= viewport.pinnedLeftInset());
    QVERIFY(propRect.x() <= viewport.width());
}

void CodeViewportTest::codeViewportDoubleClickSelectsWordWithoutJumpingToNextLine()
{
    EditorController controller;
    controller.setText(QStringLiteral("alpha = 1\n_REPO_ROOT = Path(__file__).resolve().parent\n_TOOLS_DIR = 2\n"));

    CodeViewportItem viewport;
    viewport.setCodeFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    viewport.setSize(QSizeF(640.0, 240.0));
    viewport.setController(&controller);

    const QPointF wordPos(viewport.pinnedLeftInset() + 28.0, 6.0 + viewport.lineHeight() * 1.5);
    const auto sendMouse = [&](QEvent::Type type, Qt::MouseButtons buttons) {
        QMouseEvent event(type, wordPos, wordPos, wordPos, Qt::LeftButton, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(&viewport, &event);
    };

    sendMouse(QEvent::MouseButtonPress, Qt::LeftButton);
    sendMouse(QEvent::MouseButtonRelease, Qt::NoButton);
    sendMouse(QEvent::MouseButtonPress, Qt::LeftButton);
    sendMouse(QEvent::MouseButtonDblClick, Qt::LeftButton);
    sendMouse(QEvent::MouseButtonRelease, Qt::NoButton);

    QCOMPARE(controller.selectedText(), QStringLiteral("_REPO_ROOT"));
    QCOMPARE(controller.cursorLine(), 2);

    sendMouse(QEvent::MouseButtonPress, Qt::LeftButton);
    sendMouse(QEvent::MouseButtonRelease, Qt::NoButton);
    QCOMPARE(controller.selectedText(), QStringLiteral("_REPO_ROOT = Path(__file__).resolve().parent\n"));
    QCOMPARE(controller.cursorLine(), 3);
}

void CodeViewportTest::rasterizerColorDetectionFormatConversionAndShiftClickSelection()
{
    QImage monoArgb32(4, 4, QImage::Format_ARGB32);
    monoArgb32.fill(Qt::transparent);
    monoArgb32.setPixel(1, 1, qRgba(255, 255, 255, 128));
    QVERIFY(!DistanceFieldRasterizer::hasColorPixels(monoArgb32));

    QImage coloredArgb32 = monoArgb32;
    coloredArgb32.setPixel(2, 2, qRgba(255, 40, 20, 200));
    QVERIFY(DistanceFieldRasterizer::hasColorPixels(coloredArgb32));

    QImage gray8(4, 4, QImage::Format_Grayscale8);
    gray8.fill(0x80);
    QVERIFY(DistanceFieldRasterizer::hasColorPixels(gray8));
    gray8.fill(0xFF);
    QVERIFY(!DistanceFieldRasterizer::hasColorPixels(gray8));

    QImage premulBgra(4, 4, QImage::Format_ARGB32_Premultiplied);
    premulBgra.fill(Qt::transparent);
    premulBgra.setPixel(1, 1, qRgba(200, 40, 20, 255));
    const GlyphRaster colorRaster = DistanceFieldRasterizer::extractInked(premulBgra, QPoint(0, 0), 1.0, true);
    QCOMPARE(colorRaster.image.format(), QImage::Format_RGBA8888_Premultiplied);
    const uchar *px = colorRaster.image.constScanLine(0);
    QCOMPARE(px[0], uchar(200));
    QCOMPARE(px[1], uchar(40));
    QCOMPARE(px[2], uchar(20));
    QCOMPARE(px[3], uchar(255));

    // Rapid Shift+click extends selection rather than triggering double-click word selection.
    EditorController controller;
    controller.setText(QStringLiteral("alpha_beta gamma\n"));
    CodeViewportItem viewport;
    viewport.setCodeFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    viewport.setSize(QSizeF(640.0, 240.0));
    viewport.setController(&controller);
    const QPointF p1(viewport.pinnedLeftInset() + 18.0, 6.0 + viewport.lineHeight() * 0.5);
    const QPointF p2(p1.x() + 4.0, p1.y());
    QMouseEvent press1(QEvent::MouseButtonPress, p1, p1, p1, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent rel1(QEvent::MouseButtonRelease, p1, p1, p1, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QMouseEvent shiftPress(QEvent::MouseButtonPress, p2, p2, p2, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    QMouseEvent shiftRel(QEvent::MouseButtonRelease, p2, p2, p2, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&viewport, &press1);
    QCoreApplication::sendEvent(&viewport, &rel1);
    const int anchorAfterFirst = controller.cursorOffset();
    QCoreApplication::sendEvent(&viewport, &shiftPress);
    QCoreApplication::sendEvent(&viewport, &shiftRel);
    QCOMPARE(controller.selectionAnchor(), anchorAfterFirst);
    QVERIFY(controller.selectedText() != QStringLiteral("alpha_beta"));

    // Split-diff selectAll defaults to right side when oldText is empty on all rows.
    const QVariantList addedOnly{
        QVariantMap{{QStringLiteral("kind"), QStringLiteral("add")},
                    {QStringLiteral("oldLine"), 0},
                    {QStringLiteral("newLine"), 1},
                    {QStringLiteral("oldText"), QString()},
                    {QStringLiteral("newText"), QStringLiteral("added line")}},
    };
    viewport.setMode(QStringLiteral("split"));
    viewport.setDiffLines(addedOnly);
    viewport.selectAll();
    QVERIFY(viewport.hasSelection());
}

void CodeViewportTest::sceneGraphMeshesDetachEmptyNodesAndTrackMaterials()
{
    QSGNode coloredParent;
    ColoredMeshNode colored;
    QVERIFY(!colored.beginWrite(&coloredParent, 0, 0));
    QCOMPARE(coloredParent.childCount(), 0);
    QVERIFY(!colored.isAttached());

    QSGGeometry::ColoredPoint2D quad[4];
    quad[0].set(0.0f, 0.0f, 255, 0, 0, 255);
    quad[1].set(10.0f, 0.0f, 255, 0, 0, 255);
    quad[2].set(0.0f, 10.0f, 255, 0, 0, 255);
    quad[3].set(10.0f, 10.0f, 255, 0, 0, 255);
    const quint32 quadIndices[6]{0, 1, 2, 2, 1, 3};

    colored.sync(&coloredParent, quad, 4, quadIndices, 6);
    QVERIFY(colored.isAttached());
    QCOMPARE(coloredParent.childCount(), 1);
    QSGGeometryNode *firstNode = colored.geometryNode();
    QVERIFY(firstNode != nullptr);
    QCOMPARE(firstNode->geometry()->vertexCount(), 4);
    QCOMPARE(firstNode->geometry()->indexCount(), 6);

    QSGGeometry::ColoredPoint2D twoQuads[8]{quad[0], quad[1], quad[2], quad[3], quad[0], quad[1], quad[2], quad[3]};
    const quint32 twoQuadIndices[12]{0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7};
    colored.sync(&coloredParent, twoQuads, 8, twoQuadIndices, 12);
    QCOMPARE(colored.geometryNode(), firstNode);
    QCOMPARE(firstNode->geometry()->vertexCount(), 8);
    QCOMPARE(firstNode->geometry()->indexCount(), 12);

    colored.sync(&coloredParent, nullptr, 0, nullptr, 0);
    QVERIFY(!colored.isAttached());
    QCOMPARE(coloredParent.childCount(), 0);

    colored.sync(&coloredParent, quad, 4, quadIndices, 6);
    QVERIFY(colored.isAttached());
    QCOMPARE(coloredParent.childCount(), 1);
    colored.clear();
    QCOMPARE(coloredParent.childCount(), 0);

    QSGNode glyphParent;
    GlyphMaterialPool materials;
    GlyphMeshNode glyphMesh;
    const auto atlas = std::make_shared<GlyphAtlas>(64, 64);
    const QSGRendererInterface::GraphicsApi api = QSGRendererInterface::Unknown;

    glyphMesh.syncBatch(&glyphParent, atlas, {}, {}, materials, api, nullptr, 1.0);
    QVERIFY(!glyphMesh.hasVisualChild());
    QCOMPARE(glyphParent.childCount(), 0);

    const GlyphMeshNode::CapacityPolicy policy{16, 24, 4, 4};
    GlyphMeshNode::HardwareWriteTarget target = glyphMesh.beginHardwareWrite(&glyphParent, atlas, 4, 6, policy);
    QVERIFY(bool(target));
    QVERIFY(target.added);
    target.vertices[0] = {0.0f, 0.0f, 0.0f, 0.0f, 255, 255, 255, 255, 0, 0, 0, 0};
    target.vertices[1] = {8.0f, 0.0f, 0.0f, 0.0f, 255, 255, 255, 255, 0, 0, 0, 0};
    target.vertices[2] = {0.0f, 8.0f, 0.0f, 0.0f, 255, 255, 255, 255, 0, 0, 0, 0};
    target.vertices[3] = {8.0f, 8.0f, 0.0f, 0.0f, 255, 255, 255, 255, 0, 0, 0, 0};
    target.indices[0] = 0;
    target.indices[1] = 1;
    target.indices[2] = 2;
    target.indices[3] = 2;
    target.indices[4] = 1;
    target.indices[5] = 3;
    glyphMesh.endHardwareWrite(&glyphParent, target, 6, materials, api, true);

    QVERIFY(glyphMesh.hasVisualChild());
    QCOMPARE(glyphParent.childCount(), 1);
    QCOMPARE(materials.size(), size_t(1));
    QSGGeometryNode *glyphGeoNode = glyphMesh.geometryNode();
    QVERIFY(glyphGeoNode != nullptr);
    QCOMPARE(glyphGeoNode->geometry()->vertexCount(), 16);
    QCOMPARE(glyphGeoNode->geometry()->indexCount(), 24);
    const auto *vertData = static_cast<const span::graphics::GlyphVertex *>(glyphGeoNode->geometry()->vertexData());
    for (int i = 4; i < 16; ++i) {
        QCOMPARE(vertData[i].x, 0.0f);
        QCOMPARE(vertData[i].y, 0.0f);
        QCOMPARE(vertData[i].a, quint8(0));
    }

    GlyphMeshNode::HardwareWriteTarget shrinkWrite = glyphMesh.beginHardwareWrite(&glyphParent, atlas, 3, 3, policy);
    QVERIFY(bool(shrinkWrite));
    QVERIFY(!shrinkWrite.added);
    shrinkWrite.indices[0] = 0;
    shrinkWrite.indices[1] = 1;
    shrinkWrite.indices[2] = 2;
    glyphMesh.endHardwareWrite(&glyphParent, shrinkWrite, 3, materials, api, true);
    QCOMPARE(glyphMesh.geometryNode(), glyphGeoNode);
    const quint32 *idxData = glyphGeoNode->geometry()->indexDataAsUInt();
    QCOMPARE(idxData[3], quint32(0));
    QCOMPARE(idxData[4], quint32(0));
    QCOMPARE(idxData[5], quint32(0));

    glyphMesh.setBlinkVisible(materials, api, false);
    QVERIFY(!materials.materialFor(atlas, api).material->blinkVisible());

    glyphMesh.clear();
    QCOMPARE(glyphParent.childCount(), 0);
    materials.prune({});
    QCOMPARE(materials.size(), size_t(0));
}

namespace spantui::test {
std::unique_ptr<QObject> createCodeViewportTest()
{
    return std::make_unique<CodeViewportTest>();
}
} // namespace spantui::test

#include "code_viewport_test.moc"
