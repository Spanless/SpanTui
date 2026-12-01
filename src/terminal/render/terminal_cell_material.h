#pragma once

#include "terminal/render/terminal_glyph_atlas.h"

#include <QImage>
#include <QRectF>
#include <QSGGeometry>
#include <QSGMaterial>
#include <QSGTexture>
#include <QVector>

#include <memory>
#include <utility>

class QRhiTexture;

namespace span::terminal {

struct TerminalCellVertex;

struct TerminalFieldText {
    static std::pair<float, float> alphaRange(float scale);
    static float coverage(float distance, float scale);
};

class TerminalAtlasTexture final : public QSGTexture {
public:
    TerminalAtlasTexture(std::shared_ptr<const TerminalGlyphAtlas> atlas, TerminalGlyphAtlas::Page page);
    ~TerminalAtlasTexture() override;

    const TerminalGlyphAtlas *atlas() const { return m_atlas.get(); }

    qint64 comparisonKey() const override;
    QRhiTexture *rhiTexture() const override;
    QSize textureSize() const override;
    bool hasAlphaChannel() const override { return true; }
    bool hasMipmaps() const override { return false; }
    void commitTextureOperations(QRhi *rhi, QRhiResourceUpdateBatch *resourceUpdates) override;

private:
    std::shared_ptr<const TerminalGlyphAtlas> m_atlas;
    TerminalGlyphAtlas::Page m_page;
    QRhiTexture *m_texture = nullptr;
    quint64 m_uploaded = 0;
};

class TerminalCellMaterial final : public QSGMaterial {
public:
    TerminalCellMaterial(TerminalAtlasTexture *mask, TerminalAtlasTexture *colors, bool subpixel);

    static bool supportsSubpixel(QSGRendererInterface::GraphicsApi api);
    static const QSGGeometry::AttributeSet &attributes();

    TerminalAtlasTexture *mask() const { return m_mask; }
    TerminalAtlasTexture *colors() const { return m_colors; }
    bool blinkVisible() const { return m_blinkVisible; }
    bool setBlinkVisible(bool visible);

    QSGMaterialType *type() const override;
    QSGMaterialShader *createShader(QSGRendererInterface::RenderMode renderMode) const override;
    int compare(const QSGMaterial *other) const override;

private:
    TerminalAtlasTexture *m_mask;
    TerminalAtlasTexture *m_colors;
    bool m_subpixel;
    bool m_blinkVisible = true;
};

class TerminalCellRasterizer final {
public:
    explicit TerminalCellRasterizer(std::shared_ptr<const TerminalGlyphAtlas> atlas);

    QImage paint(const QVector<TerminalCellVertex> &vertices, const QVector<quint32> &indices, qreal devicePixelRatio,
                 QRectF *bounds, bool blinkVisible = true);

private:
    std::shared_ptr<const TerminalGlyphAtlas> m_atlas;
    QImage m_mask;
    QImage m_colors;
    quint64 m_maskRevision = 0;
    quint64 m_colorRevision = 0;
};

} // namespace span::terminal
