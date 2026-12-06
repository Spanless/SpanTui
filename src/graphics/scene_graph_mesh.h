#pragma once

#include "graphics/glyph_material.h"

#include <QRectF>
#include <QSet>

#include <memory>
#include <unordered_map>

class QQuickWindow;
class QSGGeometryNode;
class QSGNode;
class QSGSimpleTextureNode;

namespace span::graphics {

class ColoredMeshNode {
public:
    struct WriteTarget {
        QSGGeometry::ColoredPoint2D *vertices = nullptr;
        quint32 *indices = nullptr;
        bool added = false;

        explicit operator bool() const { return vertices != nullptr && indices != nullptr; }
    };

    ColoredMeshNode() = default;
    ColoredMeshNode(const ColoredMeshNode &) = delete;
    ColoredMeshNode &operator=(const ColoredMeshNode &) = delete;
    ColoredMeshNode(ColoredMeshNode &&other) noexcept;
    ColoredMeshNode &operator=(ColoredMeshNode &&other) noexcept;

    void clear();
    bool isAttached() const { return m_node != nullptr; }
    QSGGeometryNode *geometryNode() const { return m_node; }

    // Empty counts detach the node; QSGBatchRenderer skips 0-vertex elements and ignores later DirtyGeometry.
    WriteTarget beginWrite(QSGNode *parent, int vertexCount, int indexCount);
    void endWrite(QSGNode *parent, const WriteTarget &target);

    void sync(QSGNode *parent, const QSGGeometry::ColoredPoint2D *vertices, int vertexCount, const quint32 *indices,
              int indexCount);

private:
    QSGGeometryNode *m_node = nullptr;
};

class GlyphMaterialPool {
public:
    struct Entry {
        std::unique_ptr<GlyphAtlasTexture> mask;
        std::unique_ptr<GlyphAtlasTexture> colors;
        std::unique_ptr<GlyphMaterial> material;
        std::unique_ptr<GlyphBatchRasterizer> rasterizer;
    };

    Entry &materialFor(const std::shared_ptr<const GlyphAtlas> &atlas, QSGRendererInterface::GraphicsApi api,
                       bool blinkVisible = true);
    void prune(const QSet<const GlyphAtlas *> &liveAtlases);
    void clear() { m_entries.clear(); }
    size_t size() const { return m_entries.size(); }

private:
    std::unordered_map<const GlyphAtlas *, Entry> m_entries;
};

// Detach GlyphMeshNode children before destroying GlyphMaterialPool (base ~QSGNode runs after members).
class GlyphMeshNode {
public:
    struct CapacityPolicy {
        int minVertices = 0;
        int minIndices = 0;
        int growthDivisor = 0;
        int shrinkFactor = 0;
    };

    struct HardwareWriteTarget {
        GlyphVertex *vertices = nullptr;
        quint32 *indices = nullptr;
        bool added = false;

        explicit operator bool() const { return vertices != nullptr && indices != nullptr; }
    };

    GlyphMeshNode() = default;
    GlyphMeshNode(const GlyphMeshNode &) = delete;
    GlyphMeshNode &operator=(const GlyphMeshNode &) = delete;
    GlyphMeshNode(GlyphMeshNode &&other) noexcept;
    GlyphMeshNode &operator=(GlyphMeshNode &&other) noexcept;

    void clear();
    bool hasVisualChild() const { return m_geometryNode != nullptr || m_imageNode != nullptr; }
    const std::shared_ptr<const GlyphAtlas> &atlas() const { return m_atlas; }
    QSGGeometryNode *geometryNode() const { return m_geometryNode; }
    QSGSimpleTextureNode *imageNode() const { return m_imageNode; }

    HardwareWriteTarget beginHardwareWrite(QSGNode *parent, const std::shared_ptr<const GlyphAtlas> &atlas,
                                           int neededVertices, int neededIndices);
    HardwareWriteTarget beginHardwareWrite(QSGNode *parent, const std::shared_ptr<const GlyphAtlas> &atlas,
                                           int neededVertices, int neededIndices, const CapacityPolicy &policy);
    void endHardwareWrite(QSGNode *parent, const HardwareWriteTarget &target, int writtenIndices,
                          GlyphMaterialPool &materials, QSGRendererInterface::GraphicsApi api,
                          bool blinkVisible = true);

    void syncSoftware(QSGNode *parent, const std::shared_ptr<const GlyphAtlas> &atlas,
                      const QVector<GlyphVertex> &vertices, const QVector<quint32> &indices,
                      GlyphMaterialPool &materials, QSGRendererInterface::GraphicsApi api, QQuickWindow *window,
                      qreal dpr, bool blinkVisible = true, const QRectF &clipRect = {});

    void syncBatch(QSGNode *parent, const std::shared_ptr<const GlyphAtlas> &atlas,
                   const QVector<GlyphVertex> &vertices, const QVector<quint32> &indices, GlyphMaterialPool &materials,
                   QSGRendererInterface::GraphicsApi api, QQuickWindow *window, qreal dpr, bool blinkVisible = true,
                   const QRectF &softwareClip = {});

    void setBlinkVisible(GlyphMaterialPool &materials, QSGRendererInterface::GraphicsApi api, bool blinkVisible);

private:
    void clearGeometryNode();
    void clearImageNode();
    bool syncMaterial(GlyphMaterial *material);

    std::shared_ptr<const GlyphAtlas> m_atlas;
    QSGGeometryNode *m_geometryNode = nullptr;
    QSGSimpleTextureNode *m_imageNode = nullptr;
    std::unique_ptr<QSGTexture> m_imageTexture;
    int m_usedIndices = 0;
    quint64 m_appliedMaterialRevision = 0;
};

} // namespace span::graphics
