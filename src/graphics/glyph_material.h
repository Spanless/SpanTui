#pragma once

#include "graphics/glyph_atlas.h"
#include "graphics/glyph_vertex.h"

#include <QImage>
#include <QRectF>
#include <QSGGeometry>
#include <QSGMaterial>
#include <QSGRendererInterface>
#include <QSGTexture>
#include <QVector>

#include <memory>
#include <utility>

class QRhiTexture;

namespace span::graphics {

struct FieldText {
    static std::pair<float, float> alphaRange(float scale);
    static float coverage(float distance, float scale);
};

class GlyphAtlasTexture final : public QSGTexture {
public:
    GlyphAtlasTexture(std::shared_ptr<const GlyphAtlas> atlas, GlyphAtlas::Page page);
    ~GlyphAtlasTexture() override;

    const GlyphAtlas *atlas() const { return m_atlas.get(); }

    qint64 comparisonKey() const override;
    QRhiTexture *rhiTexture() const override;
    QSize textureSize() const override;
    bool hasAlphaChannel() const override { return true; }
    bool hasMipmaps() const override { return false; }
    void commitTextureOperations(QRhi *rhi, QRhiResourceUpdateBatch *resourceUpdates) override;

private:
    struct SharedPage;

    std::shared_ptr<const GlyphAtlas> m_atlas;
    GlyphAtlas::Page m_page;
    std::shared_ptr<SharedPage> m_shared;
};

class GlyphMaterial final : public QSGMaterial {
public:
    GlyphMaterial(GlyphAtlasTexture *mask, GlyphAtlasTexture *colors, bool subpixel);

    static bool supportsSubpixel(QSGRendererInterface::GraphicsApi api);
    static const QSGGeometry::AttributeSet &attributes();

    GlyphAtlasTexture *mask() const { return m_mask; }
    GlyphAtlasTexture *colors() const { return m_colors; }
    bool blinkVisible() const { return m_blinkVisible; }
    bool setBlinkVisible(bool visible);
    quint64 revision() const { return m_revision; }

    QSGMaterialType *type() const override;
    QSGMaterialShader *createShader(QSGRendererInterface::RenderMode renderMode) const override;
    int compare(const QSGMaterial *other) const override;

private:
    GlyphAtlasTexture *m_mask;
    GlyphAtlasTexture *m_colors;
    bool m_subpixel;
    bool m_blinkVisible = true;
    quint64 m_revision = 1;
};

class GlyphBatchRasterizer final {
public:
    explicit GlyphBatchRasterizer(std::shared_ptr<const GlyphAtlas> atlas);

    QImage paint(const QVector<GlyphVertex> &vertices, const QVector<quint32> &indices, qreal devicePixelRatio,
                 QRectF *bounds, bool blinkVisible = true, const QRectF &clipRect = {});

private:
    std::shared_ptr<const GlyphAtlas> m_atlas;
    QImage m_mask;
    QImage m_colors;
    quint64 m_maskRevision = 0;
    quint64 m_colorRevision = 0;
};

} // namespace span::graphics
