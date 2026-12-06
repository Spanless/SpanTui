#include "graphics/glyph_material.h"

#include "graphics/triangle_raster.h"

#include <QHash>
#include <QMatrix4x4>
#include <QMutex>
#include <QMutexLocker>
#include <QSGMaterialShader>
#include <QSet>
#include <QVarLengthArray>
#include <rhi/qrhi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>

namespace span::graphics {

namespace {

constexpr float kFieldBase = 0.5f;
constexpr float kFieldDeviation = 0.065f;
constexpr float kFieldFullDeviationScale = 0.15f;
constexpr float kFieldNoDeviationScale = 0.3f;
constexpr float kFieldRange = 0.06f;
constexpr float kInv255 = 1.0f / 255.0f;
constexpr uchar kTransparentPixel[4] = {0, 0, 0, 0};

} // namespace

struct GlyphAtlasTexture::SharedPage {
    struct Key {
        const GlyphAtlas *atlas = nullptr;
        GlyphAtlas::Page page = GlyphAtlas::Page::Mask;

        bool operator==(const Key &other) const noexcept { return atlas == other.atlas && page == other.page; }

        friend size_t qHash(const Key &key, size_t seed = 0) noexcept
        {
            return qHashMulti(seed, key.atlas, int(key.page));
        }
    };

    struct Bucket {
        QMutex mutex;
        std::atomic<QRhi *> rhi{nullptr};
        QRhiTexture *placeholder = nullptr;
        QHash<Key, std::weak_ptr<SharedPage>> pages;
        QSet<SharedPage *> livePages;
    };

    struct Registry {
        QMutex mutex;
        QHash<QRhi *, std::shared_ptr<Bucket>> buckets;
    };

    std::shared_ptr<Bucket> bucket;
    Key key;
    QRhiTexture *texture = nullptr;
    quint64 uploaded = 0;

    ~SharedPage()
    {
        if (!bucket) return;
        QMutexLocker lock(&bucket->mutex);
        bucket->livePages.remove(this);
        if (const auto it = bucket->pages.find(key); it != bucket->pages.end() && it->expired()) {
            bucket->pages.erase(it);
        }
        if (texture) {
            // Live QRhi defers GPU teardown safely; cleanup callback already destroyed textures if QRhi is gone.
            if (bucket->rhi.load(std::memory_order_acquire) != nullptr) texture->deleteLater();
            texture = nullptr;
        }
    }

    static Registry &registry()
    {
        static Registry instance;
        return instance;
    }

    static void onRhiCleanup(QRhi *dyingRhi, const std::weak_ptr<Bucket> &weakBucket)
    {
        const std::shared_ptr<Bucket> liveBucket = weakBucket.lock();
        {
            Registry &reg = registry();
            QMutexLocker lock(&reg.mutex);
            const auto it = reg.buckets.find(dyingRhi);
            if (it != reg.buckets.end() && (!liveBucket || *it == liveBucket)) {
                reg.buckets.erase(it);
            }
        }
        if (!liveBucket) return;
        QMutexLocker lock(&liveBucket->mutex);
        liveBucket->rhi.store(nullptr, std::memory_order_release);
        for (SharedPage *page : std::as_const(liveBucket->livePages)) {
            delete page->texture;
            page->texture = nullptr;
            page->uploaded = 0;
        }
        liveBucket->livePages.clear();
        liveBucket->pages.clear();
        delete liveBucket->placeholder;
        liveBucket->placeholder = nullptr;
    }

    static std::shared_ptr<Bucket> acquireBucket(QRhi *rhi)
    {
        Registry &reg = registry();
        std::shared_ptr<Bucket> foundBucket;
        bool registered = false;
        {
            QMutexLocker lock(&reg.mutex);
            if (const auto it = reg.buckets.constFind(rhi); it != reg.buckets.cend()) {
                return *it;
            }
            foundBucket = std::make_shared<Bucket>();
            foundBucket->rhi.store(rhi, std::memory_order_relaxed);
            reg.buckets.insert(rhi, foundBucket);
            registered = true;
        }
        if (registered) {
            std::weak_ptr<Bucket> weakBucket = foundBucket;
            rhi->addCleanupCallback(foundBucket.get(),
                                    [weakBucket](QRhi *dyingRhi) { onRhiCleanup(dyingRhi, weakBucket); });
        }
        return foundBucket;
    }

    static std::shared_ptr<SharedPage> acquire(QRhi *rhi, const GlyphAtlas *atlas, GlyphAtlas::Page page)
    {
        const std::shared_ptr<Bucket> targetBucket = acquireBucket(rhi);
        const Key pageKey{atlas, page};
        QMutexLocker lock(&targetBucket->mutex);
        if (const auto it = targetBucket->pages.constFind(pageKey); it != targetBucket->pages.cend()) {
            if (std::shared_ptr<SharedPage> existing = it->lock()) return existing;
        }
        auto created = std::make_shared<SharedPage>();
        created->bucket = targetBucket;
        created->key = pageKey;
        targetBucket->pages.insert(pageKey, created);
        targetBucket->livePages.insert(created.get());
        return created;
    }

    static void ensurePlaceholder(Bucket &targetBucket, QRhi *rhi, QRhiResourceUpdateBatch *resourceUpdates)
    {
        if (targetBucket.placeholder) return;
        QRhiTexture *placeholder = rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1));
        if (!placeholder->create()) {
            delete placeholder;
            return;
        }
        QRhiTextureSubresourceUploadDescription sub(kTransparentPixel, sizeof(kTransparentPixel));
        resourceUpdates->uploadTexture(placeholder, QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, sub)));
        QMutexLocker lock(&targetBucket.mutex);
        if (targetBucket.placeholder) {
            placeholder->deleteLater();
        } else {
            targetBucket.placeholder = placeholder;
        }
    }
};

namespace {

bool isAxisAlignedSolidQuad(const QVector<GlyphVertex> &vertices, const QVector<quint32> &indices, qsizetype index,
                            const GlyphVertex *(&corners)[4])
{
    if (index + 5 >= indices.size()) return false;
    const quint32 i0 = indices.at(index);
    const quint32 i1 = indices.at(index + 1);
    const quint32 i2 = indices.at(index + 2);
    const quint32 i3 = indices.at(index + 3);
    const quint32 i4 = indices.at(index + 4);
    const quint32 i5 = indices.at(index + 5);
    if (!((i3 == i2 && i4 == i1) || (i3 == i1 && i4 == i2))) return false;
    const GlyphVertex &v0 = vertices.at(i0);
    const GlyphVertex &v1 = vertices.at(i1);
    const GlyphVertex &v2 = vertices.at(i2);
    const GlyphVertex &v3 = vertices.at(i5);
    if (v0.field != 0 || v0.color != 0 || v1.field != 0 || v1.color != 0 || v2.field != 0 || v2.color != 0
        || v3.field != 0 || v3.color != 0) {
        return false;
    }
    if (v0.blink != v1.blink || v0.blink != v2.blink || v0.blink != v3.blink) return false;
    if (v0.y != v1.y || v0.x != v2.x || v2.y != v3.y || v1.x != v3.x) return false;
    if (!(v1.x > v0.x && v2.y > v0.y)) return false;
    if (v0.u != v1.u || v0.u != v2.u || v0.u != v3.u || v0.v != v1.v || v0.v != v2.v || v0.v != v3.v) return false;
    if (v0.r != v1.r || v0.g != v1.g || v0.b != v1.b || v0.a != v1.a || v0.r != v2.r || v0.g != v2.g || v0.b != v2.b
        || v0.a != v2.a || v0.r != v3.r || v0.g != v3.g || v0.b != v3.b || v0.a != v3.a) {
        return false;
    }
    corners[0] = &v0;
    corners[1] = &v1;
    corners[2] = &v2;
    corners[3] = &v3;
    return true;
}

class GlyphShader final : public QSGMaterialShader {
public:
    explicit GlyphShader(bool subpixel)
    {
        setShaderFileName(VertexStage, QStringLiteral(":/shaders/graphics/glyph_quad.vert.qsb"));
        setShaderFileName(FragmentStage,
                          subpixel ? QStringLiteral(":/shaders/graphics/glyph_quad_subpixel.frag.qsb")
                                   : QStringLiteral(":/shaders/graphics/glyph_quad.frag.qsb"));
        if (subpixel) setFlag(UpdatesGraphicsPipelineState);
    }

    bool updateUniformData(RenderState &state, QSGMaterial *newMaterial, QSGMaterial *) override
    {
        // std140 (144B): modelView, projection, qt_Opacity, dpr, maskSize, blinkOpacity.
        QByteArray *buffer = state.uniformData();
        bool changed = false;
        if (state.isMatrixDirty()) {
            std::memcpy(buffer->data(), state.modelViewMatrix().constData(), 64);
            std::memcpy(buffer->data() + 64, state.projectionMatrix().constData(), 64);
            changed = true;
        }
        if (state.isOpacityDirty()) {
            const float opacity = state.opacity();
            std::memcpy(buffer->data() + 128, &opacity, sizeof(opacity));
            changed = true;
        }
        const auto *material = static_cast<GlyphMaterial *>(newMaterial);
        const GlyphAtlas *atlas = material->mask()->atlas();
        const float constants[] = {
            float(state.devicePixelRatio()),
            float(atlas->size(GlyphAtlas::Page::Mask)),
            material->blinkVisible() ? 1.0f : 0.0f,
        };
        if (std::memcmp(buffer->data() + 132, constants, sizeof(constants)) != 0) {
            std::memcpy(buffer->data() + 132, constants, sizeof(constants));
            changed = true;
        }
        return changed;
    }

    bool updateGraphicsPipelineState(RenderState &, GraphicsPipelineState *state, QSGMaterial *, QSGMaterial *) override
    {
        state->blendEnable = true;
        state->srcColor = GraphicsPipelineState::One;
        state->dstColor = GraphicsPipelineState::OneMinusSrc1Color;
        state->separateBlendFactors = true;
        state->srcAlpha = GraphicsPipelineState::One;
        state->dstAlpha = GraphicsPipelineState::OneMinusSrc1Alpha;
        return true;
    }

private:
    void updateSampledImage(RenderState &state, int binding, QSGTexture **texture, QSGMaterial *newMaterial,
                            QSGMaterial *) override
    {
        const auto *material = static_cast<GlyphMaterial *>(newMaterial);
        GlyphAtlasTexture *page = binding == 1 ? material->mask() : binding == 2 ? material->colors() : nullptr;
        if (!page) return;
        page->commitTextureOperations(state.rhi(), state.resourceUpdateBatch());
        *texture = page;
    }
};

} // namespace

std::pair<float, float> FieldText::alphaRange(float scale)
{
    const float lift = (std::clamp(scale, kFieldFullDeviationScale, kFieldNoDeviationScale) - kFieldFullDeviationScale)
        / (kFieldNoDeviationScale - kFieldFullDeviationScale);
    const float threshold = kFieldBase - kFieldDeviation * (1.0f - lift);
    const float spread = kFieldRange / scale;
    return {std::max(0.0f, threshold - spread), std::min(threshold + spread, 1.0f)};
}

float FieldText::coverage(float distance, float scale)
{
    const auto [low, high] = alphaRange(scale);
    if (distance <= low) return 0.0f;
    if (distance >= high) return 1.0f;
    const float t = (distance - low) / (high - low);
    return t * t * (3.0f - 2.0f * t);
}

GlyphAtlasTexture::GlyphAtlasTexture(std::shared_ptr<const GlyphAtlas> atlas, GlyphAtlas::Page page)
    : m_atlas(std::move(atlas)),
      m_page(page)
{
    setFiltering(QSGTexture::Linear);
    setMipmapFiltering(QSGTexture::None);
    setHorizontalWrapMode(QSGTexture::ClampToEdge);
    setVerticalWrapMode(QSGTexture::ClampToEdge);
}

GlyphAtlasTexture::~GlyphAtlasTexture()
{
    m_shared.reset();
}

qint64 GlyphAtlasTexture::comparisonKey() const
{
    return qint64(quintptr(m_atlas.get()) ^ (m_page == GlyphAtlas::Page::Color ? quintptr(1) : quintptr(0)));
}

QRhiTexture *GlyphAtlasTexture::rhiTexture() const
{
    if (!m_shared) return nullptr;
    if (m_shared->texture) return m_shared->texture;
    if (m_page == GlyphAtlas::Page::Color && m_shared->bucket) return m_shared->bucket->placeholder;
    return nullptr;
}

QSize GlyphAtlasTexture::textureSize() const
{
    return QSize(m_atlas->size(m_page), m_atlas->size(m_page));
}

void GlyphAtlasTexture::commitTextureOperations(QRhi *rhi, QRhiResourceUpdateBatch *resourceUpdates)
{
    if (!rhi || !resourceUpdates || !m_atlas) return;
    if (!m_shared || m_shared->bucket->rhi.load(std::memory_order_acquire) != rhi) {
        m_shared = SharedPage::acquire(rhi, m_atlas.get(), m_page);
    }

    if (m_page == GlyphAtlas::Page::Color && !m_shared->texture && m_atlas->revision(GlyphAtlas::Page::Color) == 0) {
        SharedPage::ensurePlaceholder(*m_shared->bucket, rhi, resourceUpdates);
        return;
    }

    if (!m_shared->texture) {
        const bool mask = m_page == GlyphAtlas::Page::Mask;
        QRhiTexture *created = rhi->newTexture(mask ? QRhiTexture::R8 : QRhiTexture::RGBA8, textureSize());
        if (!created->create()) {
            delete created;
            return;
        }
        QMutexLocker lock(&m_shared->bucket->mutex);
        if (m_shared->texture) {
            created->deleteLater();
        } else {
            m_shared->texture = created;
            m_shared->uploaded = 0;
        }
    }

    const QVector<GlyphAtlas::Upload> uploads = m_atlas->takeUploads(m_page, m_shared->uploaded);
    if (uploads.isEmpty()) return;
    QVarLengthArray<QRhiTextureUploadEntry, 16> entries;
    entries.reserve(uploads.size());
    for (const GlyphAtlas::Upload &upload : uploads) {
        QRhiTextureSubresourceUploadDescription description(upload.image);
        description.setDestinationTopLeft(upload.position);
        entries.push_back(QRhiTextureUploadEntry(0, 0, description));
    }
    QRhiTextureUploadDescription description;
    description.setEntries(entries.cbegin(), entries.cend());
    resourceUpdates->uploadTexture(m_shared->texture, description);
}

GlyphMaterial::GlyphMaterial(GlyphAtlasTexture *mask, GlyphAtlasTexture *colors, bool subpixel)
    : m_mask(mask),
      m_colors(colors),
      m_subpixel(subpixel)
{
    setFlag(QSGMaterial::Blending | QSGMaterial::RequiresFullMatrix);
}

bool GlyphMaterial::supportsSubpixel(QSGRendererInterface::GraphicsApi api)
{
    // Dual-source subpixel shader is built for Direct3D only.
    return api == QSGRendererInterface::Direct3D11 || api == QSGRendererInterface::Direct3D12;
}

const QSGGeometry::AttributeSet &GlyphMaterial::attributes()
{
    static const QSGGeometry::Attribute data[] = {
        QSGGeometry::Attribute::createWithAttributeType(0, 2, QSGGeometry::FloatType, QSGGeometry::PositionAttribute),
        QSGGeometry::Attribute::createWithAttributeType(1, 2, QSGGeometry::FloatType, QSGGeometry::TexCoordAttribute),
        QSGGeometry::Attribute::createWithAttributeType(2, 4, QSGGeometry::UnsignedByteType,
                                                        QSGGeometry::ColorAttribute),
        QSGGeometry::Attribute::createWithAttributeType(3, 4, QSGGeometry::UnsignedByteType,
                                                        QSGGeometry::UnknownAttribute),
    };
    static const QSGGeometry::AttributeSet set = {4, int(sizeof(GlyphVertex)), data};
    return set;
}

bool GlyphMaterial::setBlinkVisible(bool visible)
{
    if (m_blinkVisible == visible) return false;
    m_blinkVisible = visible;
    ++m_revision;
    return true;
}

QSGMaterialType *GlyphMaterial::type() const
{
    static QSGMaterialType greyscale;
    static QSGMaterialType subpixel;
    return m_subpixel ? &subpixel : &greyscale;
}

QSGMaterialShader *GlyphMaterial::createShader(QSGRendererInterface::RenderMode) const
{
    return new GlyphShader(m_subpixel);
}

int GlyphMaterial::compare(const QSGMaterial *other) const
{
    const auto *rhs = static_cast<const GlyphMaterial *>(other);
    const qint64 leftMask = m_mask->comparisonKey();
    const qint64 rightMask = rhs->m_mask->comparisonKey();
    if (leftMask != rightMask) return leftMask < rightMask ? -1 : 1;
    const qint64 leftColors = m_colors->comparisonKey();
    const qint64 rightColors = rhs->m_colors->comparisonKey();
    if (leftColors != rightColors) return leftColors < rightColors ? -1 : 1;
    return int(m_blinkVisible) - int(rhs->m_blinkVisible);
}

GlyphBatchRasterizer::GlyphBatchRasterizer(std::shared_ptr<const GlyphAtlas> atlas) : m_atlas(std::move(atlas))
{
    const int maskSize = m_atlas->size(GlyphAtlas::Page::Mask);
    m_mask = QImage(maskSize, maskSize, QImage::Format_Alpha8);
    m_mask.fill(0);
}

QImage GlyphBatchRasterizer::paint(const QVector<GlyphVertex> &vertices, const QVector<quint32> &indices,
                                   qreal devicePixelRatio, QRectF *bounds, bool blinkVisible, const QRectF &clipRect)
{
    const auto mirror = [this](GlyphAtlas::Page page, QImage &texels, quint64 &revision, QImage::Format format) {
        const QVector<GlyphAtlas::Upload> uploads = m_atlas->takeUploads(page, revision);
        if (uploads.isEmpty()) return;
        if (texels.isNull()) {
            const int dim = m_atlas->size(page);
            texels = QImage(dim, dim, format);
            texels.fill(0);
        }
        const int depth = texels.depth() / 8;
        uchar *dstBits = texels.bits();
        const qsizetype dstStride = texels.bytesPerLine();
        for (const GlyphAtlas::Upload &upload : uploads) {
            const uchar *srcBits = upload.image.constBits();
            const qsizetype srcStride = upload.image.bytesPerLine();
            const size_t rowBytes = size_t(upload.image.width()) * depth;
            for (int y = 0; y < upload.image.height(); ++y) {
                std::memcpy(dstBits + qsizetype(upload.position.y() + y) * dstStride
                                + qsizetype(upload.position.x()) * depth,
                            srcBits + qsizetype(y) * srcStride, rowBytes);
            }
        }
    };
    mirror(GlyphAtlas::Page::Mask, m_mask, m_maskRevision, QImage::Format_Alpha8);
    mirror(GlyphAtlas::Page::Color, m_colors, m_colorRevision, QImage::Format_RGBA8888_Premultiplied);

    const float dpr = float(devicePixelRatio);
    float left = std::numeric_limits<float>::max();
    float top = left;
    float right = std::numeric_limits<float>::lowest();
    float bottom = right;
    for (const GlyphVertex &vertex : vertices) {
        if (!blinkVisible && vertex.blink != 0) continue;
        left = std::min(left, vertex.x * dpr);
        top = std::min(top, vertex.y * dpr);
        right = std::max(right, vertex.x * dpr);
        bottom = std::max(bottom, vertex.y * dpr);
    }
    if (!clipRect.isEmpty()) {
        left = std::max(left, float(clipRect.left() * dpr));
        top = std::max(top, float(clipRect.top() * dpr));
        right = std::min(right, float(clipRect.right() * dpr));
        bottom = std::min(bottom, float(clipRect.bottom() * dpr));
    }
    if (!(right > left && bottom > top)) return {};
    const int originX = int(std::floor(left));
    const int originY = int(std::floor(top));
    const int width = int(std::ceil(right)) - originX;
    const int height = int(std::ceil(bottom)) - originY;
    QImage image(width, height, QImage::Format_RGBA8888_Premultiplied);
    image.fill(Qt::transparent);

    uchar *dstBits = image.bits();
    const qsizetype dstStride = image.bytesPerLine();
    const int texels = m_mask.width();
    const uchar *maskBits = m_mask.constBits();
    const qsizetype maskStride = m_mask.bytesPerLine();
    const auto maskTexelByte = [maskBits, maskStride, texels](int tx, int ty) {
        return maskBits[qsizetype(std::clamp(ty, 0, texels - 1)) * maskStride + std::clamp(tx, 0, texels - 1)];
    };
    const auto maskTexel = [&maskTexelByte](int tx, int ty) { return maskTexelByte(tx, ty) * kInv255; };
    const auto distance = [texels, &maskTexel](float u, float v) {
        const float x = u * texels - 0.5f;
        const float y = v * texels - 0.5f;
        const int leftTex = int(std::floor(x));
        const int topTex = int(std::floor(y));
        const float fx = x - leftTex;
        const float fy = y - topTex;
        return (maskTexel(leftTex, topTex) * (1 - fx) + maskTexel(leftTex + 1, topTex) * fx) * (1 - fy)
            + (maskTexel(leftTex, topTex + 1) * (1 - fx) + maskTexel(leftTex + 1, topTex + 1) * fx) * fy;
    };
    const int colorTexels = m_colors.width();
    const uchar *colorBits = m_colors.isNull() ? nullptr : m_colors.constBits();
    const qsizetype colorStride = m_colors.isNull() ? 0 : m_colors.bytesPerLine();

    for (qsizetype index = 0; index + 2 < indices.size(); index += 3) {
        const GlyphVertex *quad[4];
        if (isAxisAlignedSolidQuad(vertices, indices, index, quad)) {
            index += 3;
            const GlyphVertex &v0 = *quad[0];
            const GlyphVertex &v3 = *quad[3];
            if ((!blinkVisible && v0.blink != 0) || v0.a == 0) continue;
            const uchar maskByte = maskTexelByte(int(v0.u * texels), int(v0.v * texels));
            if (maskByte == 0) continue;
            const int firstX = std::max(0, int(std::ceil(v0.x * dpr - originX - 0.5f)));
            const int endX = std::min(width, int(std::ceil(v3.x * dpr - originX - 0.5f)));
            const int firstY = std::max(0, int(std::ceil(v0.y * dpr - originY - 0.5f)));
            const int endY = std::min(height, int(std::ceil(v3.y * dpr - originY - 0.5f)));
            if (firstX >= endX || firstY >= endY) continue;
            if (maskByte == 255 && v0.a == 255) {
                const uchar fill[4] = {v0.r, v0.g, v0.b, 255};
                for (int py = firstY; py < endY; ++py) {
                    uchar *row = dstBits + qsizetype(py) * dstStride + qsizetype(firstX) * 4;
                    for (int px = firstX; px < endX; ++px, row += 4) std::memcpy(row, fill, sizeof(fill));
                }
            } else {
                const float coverage = maskByte * kInv255;
                const float src[4] = {coverage * v0.r, coverage * v0.g, coverage * v0.b, coverage * v0.a};
                const float dstFactor = (255.0f - src[3]) * kInv255;
                for (int py = firstY; py < endY; ++py) {
                    uchar *row = dstBits + qsizetype(py) * dstStride + qsizetype(firstX) * 4;
                    for (int px = firstX; px < endX; ++px, row += 4) {
                        for (int channel = 0; channel < 4; ++channel) {
                            row[channel] =
                                uchar(std::clamp(std::lround(src[channel] + row[channel] * dstFactor), 0L, 255L));
                        }
                    }
                }
            }
            continue;
        }

        const GlyphVertex *corner[3] = {&vertices.at(indices.at(index)), &vertices.at(indices.at(index + 1)),
                                        &vertices.at(indices.at(index + 2))};
        if (!blinkVisible && corner[0]->blink != 0) continue;
        const bool field = corner[0]->field != 0;
        const bool color = corner[0]->color != 0;
        if (color && !colorBits) continue;
        float x[3];
        float y[3];
        for (int k = 0; k < 3; ++k) {
            x[k] = corner[k]->x * dpr - originX;
            y[k] = corner[k]->y * dpr - originY;
        }
        float fieldLow = 0.0f;
        float fieldHigh = 1.0f;
        float fieldInvRange = 0.0f;
        if (field) {
            float fieldScale = 1.0f;
            const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            if (area != 0.0f) {
                const float du =
                    ((corner[1]->u - corner[0]->u) * (y[2] - y[0]) - (corner[2]->u - corner[0]->u) * (y[1] - y[0]))
                    / area;
                if (du != 0.0f) fieldScale = 1.0f / std::abs(du * texels);
            }
            const auto [low, high] = FieldText::alphaRange(fieldScale);
            fieldLow = low;
            fieldHigh = high;
            if (fieldHigh > fieldLow) fieldInvRange = 1.0f / (fieldHigh - fieldLow);
        }
        rasterizeTriangle(x, y, width, height, [&](int px, int py, const float (&weights)[3]) {
            float u = 0;
            float v = 0;
            float ink[4] = {0, 0, 0, 0};
            for (int k = 0; k < 3; ++k) {
                u += weights[k] * corner[k]->u;
                v += weights[k] * corner[k]->v;
                ink[0] += weights[k] * corner[k]->r;
                ink[1] += weights[k] * corner[k]->g;
                ink[2] += weights[k] * corner[k]->b;
                ink[3] += weights[k] * corner[k]->a;
            }
            float scale[4];
            if (color) {
                const int tx = std::clamp(int(u * colorTexels), 0, colorTexels - 1);
                const int ty = std::clamp(int(v * colorTexels), 0, colorTexels - 1);
                const uchar *texel = colorBits + qsizetype(ty) * colorStride + qsizetype(tx) * 4;
                for (int channel = 0; channel < 4; ++channel) scale[channel] = texel[channel] * kInv255;
            } else {
                float coverage = 0.0f;
                if (field) {
                    const float d = distance(u, v);
                    if (d >= fieldHigh) {
                        coverage = 1.0f;
                    } else if (d > fieldLow) {
                        const float t = (d - fieldLow) * fieldInvRange;
                        coverage = t * t * (3.0f - 2.0f * t);
                    }
                } else {
                    coverage = maskTexel(int(u * texels), int(v * texels));
                }
                std::fill(std::begin(scale), std::end(scale), coverage);
            }
            const float sourceAlpha = scale[3] * ink[3];
            if (sourceAlpha <= 0) return;
            uchar *pixel = dstBits + qsizetype(py) * dstStride + qsizetype(px) * 4;
            const float dstFactor = (255.0f - sourceAlpha) * kInv255;
            for (int channel = 0; channel < 4; ++channel) {
                const float source = scale[channel] * ink[channel];
                const float blended = source + pixel[channel] * dstFactor;
                pixel[channel] = uchar(std::clamp(std::lround(blended), 0L, 255L));
            }
        });
    }
    *bounds = QRectF(originX / devicePixelRatio, originY / devicePixelRatio, width / devicePixelRatio,
                     height / devicePixelRatio);
    return image;
}

} // namespace span::graphics
