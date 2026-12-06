#include "graphics/scene_graph_mesh.h"

#include <QImage>
#include <QQuickWindow>
#include <QSGGeometryNode>
#include <QSGNode>
#include <QSGSimpleTextureNode>
#include <QSGVertexColorMaterial>

#include <algorithm>
#include <cstring>
#include <utility>

namespace span::graphics {

namespace {

void detachAndDelete(QSGNode *node)
{
    if (!node) return;
    if (QSGNode *owner = node->parent()) {
        owner->removeChildNode(node);
    }
    delete node;
}

} // namespace

ColoredMeshNode::ColoredMeshNode(ColoredMeshNode &&other) noexcept : m_node(std::exchange(other.m_node, nullptr)) {}

ColoredMeshNode &ColoredMeshNode::operator=(ColoredMeshNode &&other) noexcept
{
    if (this != &other) {
        clear();
        m_node = std::exchange(other.m_node, nullptr);
    }
    return *this;
}

void ColoredMeshNode::clear()
{
    detachAndDelete(m_node);
    m_node = nullptr;
}

ColoredMeshNode::WriteTarget ColoredMeshNode::beginWrite(QSGNode *parent, int vertexCount, int indexCount)
{
    if (!parent || vertexCount <= 0 || indexCount <= 0) {
        clear();
        return {};
    }

    const bool added = !m_node;
    if (added) {
        auto *geometry = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), vertexCount, indexCount,
                                         QSGGeometry::UnsignedIntType);
        geometry->setDrawingMode(QSGGeometry::DrawTriangles);
        geometry->setVertexDataPattern(QSGGeometry::DynamicPattern);
        geometry->setIndexDataPattern(QSGGeometry::DynamicPattern);
        m_node = new QSGGeometryNode;
        m_node->setGeometry(geometry);
        m_node->setMaterial(new QSGVertexColorMaterial);
        m_node->setFlags(QSGNode::OwnsGeometry | QSGNode::OwnsMaterial);
    } else {
        m_node->geometry()->allocate(vertexCount, indexCount);
    }

    QSGGeometry *geometry = m_node->geometry();
    return {geometry->vertexDataAsColoredPoint2D(), geometry->indexDataAsUInt(), added};
}

void ColoredMeshNode::endWrite(QSGNode *parent, const WriteTarget &target)
{
    if (!m_node || !target) return;
    QSGGeometry *geometry = m_node->geometry();
    geometry->markVertexDataDirty();
    geometry->markIndexDataDirty();
    if (target.added) {
        if (parent) {
            parent->appendChildNode(m_node);
        } else {
            clear();
        }
    } else {
        m_node->markDirty(QSGNode::DirtyGeometry);
    }
}

void ColoredMeshNode::sync(QSGNode *parent, const QSGGeometry::ColoredPoint2D *vertices, int vertexCount,
                           const quint32 *indices, int indexCount)
{
    if (!vertices || !indices || vertexCount <= 0 || indexCount <= 0) {
        clear();
        return;
    }
    const WriteTarget target = beginWrite(parent, vertexCount, indexCount);
    if (!target) return;
    std::memcpy(target.vertices, vertices, size_t(vertexCount) * sizeof(QSGGeometry::ColoredPoint2D));
    std::memcpy(target.indices, indices, size_t(indexCount) * sizeof(quint32));
    endWrite(parent, target);
}

GlyphMaterialPool::Entry &GlyphMaterialPool::materialFor(const std::shared_ptr<const GlyphAtlas> &atlas,
                                                         QSGRendererInterface::GraphicsApi api, bool blinkVisible)
{
    auto found = m_entries.find(atlas.get());
    if (found == m_entries.end()) {
        Entry entry;
        if (api == QSGRendererInterface::Software) {
            entry.rasterizer = std::make_unique<GlyphBatchRasterizer>(atlas);
        } else {
            entry.mask = std::make_unique<GlyphAtlasTexture>(atlas, GlyphAtlas::Page::Mask);
            entry.colors = std::make_unique<GlyphAtlasTexture>(atlas, GlyphAtlas::Page::Color);
            entry.material = std::make_unique<GlyphMaterial>(entry.mask.get(), entry.colors.get(),
                                                             GlyphMaterial::supportsSubpixel(api));
            entry.material->setBlinkVisible(blinkVisible);
        }
        found = m_entries.emplace(atlas.get(), std::move(entry)).first;
    }
    return found->second;
}

void GlyphMaterialPool::prune(const QSet<const GlyphAtlas *> &liveAtlases)
{
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        it = liveAtlases.contains(it->first) ? std::next(it) : m_entries.erase(it);
    }
}

GlyphMeshNode::GlyphMeshNode(GlyphMeshNode &&other) noexcept
    : m_atlas(std::move(other.m_atlas)),
      m_geometryNode(std::exchange(other.m_geometryNode, nullptr)),
      m_imageNode(std::exchange(other.m_imageNode, nullptr)),
      m_imageTexture(std::move(other.m_imageTexture)),
      m_usedIndices(std::exchange(other.m_usedIndices, 0)),
      m_appliedMaterialRevision(std::exchange(other.m_appliedMaterialRevision, 0))
{}

GlyphMeshNode &GlyphMeshNode::operator=(GlyphMeshNode &&other) noexcept
{
    if (this != &other) {
        clear();
        m_atlas = std::move(other.m_atlas);
        m_geometryNode = std::exchange(other.m_geometryNode, nullptr);
        m_imageNode = std::exchange(other.m_imageNode, nullptr);
        m_imageTexture = std::move(other.m_imageTexture);
        m_usedIndices = std::exchange(other.m_usedIndices, 0);
        m_appliedMaterialRevision = std::exchange(other.m_appliedMaterialRevision, 0);
    }
    return *this;
}

void GlyphMeshNode::clearGeometryNode()
{
    detachAndDelete(m_geometryNode);
    m_geometryNode = nullptr;
    m_usedIndices = 0;
    m_appliedMaterialRevision = 0;
}

void GlyphMeshNode::clearImageNode()
{
    detachAndDelete(m_imageNode);
    m_imageNode = nullptr;
    m_imageTexture.reset();
}

void GlyphMeshNode::clear()
{
    clearGeometryNode();
    clearImageNode();
    m_atlas.reset();
}

GlyphMeshNode::HardwareWriteTarget GlyphMeshNode::beginHardwareWrite(QSGNode *parent,
                                                                     const std::shared_ptr<const GlyphAtlas> &atlas,
                                                                     int neededVertices, int neededIndices)
{
    return beginHardwareWrite(parent, atlas, neededVertices, neededIndices, CapacityPolicy{});
}

GlyphMeshNode::HardwareWriteTarget GlyphMeshNode::beginHardwareWrite(QSGNode *parent,
                                                                     const std::shared_ptr<const GlyphAtlas> &atlas,
                                                                     int neededVertices, int neededIndices,
                                                                     const CapacityPolicy &policy)
{
    if (!parent || !atlas || neededVertices <= 0 || neededIndices <= 0) {
        clear();
        return {};
    }

    clearImageNode();
    m_atlas = atlas;

    const bool added = !m_geometryNode;
    if (added) {
        auto *geometry = new QSGGeometry(GlyphMaterial::attributes(), 0, 0, QSGGeometry::UnsignedIntType);
        geometry->setDrawingMode(QSGGeometry::DrawTriangles);
        geometry->setVertexDataPattern(QSGGeometry::DynamicPattern);
        geometry->setIndexDataPattern(QSGGeometry::DynamicPattern);
        m_geometryNode = new QSGGeometryNode;
        m_geometryNode->setGeometry(geometry);
        m_geometryNode->setFlag(QSGNode::OwnsGeometry);
        m_usedIndices = 0;
    }

    QSGGeometry *geometry = m_geometryNode->geometry();
    if (policy.minVertices > 0 && policy.minIndices > 0) {
        const int currentVerts = geometry->vertexCount();
        const int currentIdx = geometry->indexCount();
        const bool needsGrow = neededVertices > currentVerts || neededIndices > currentIdx;
        const bool needsShrink = policy.shrinkFactor > 1
            && ((currentVerts > policy.minVertices && neededVertices * policy.shrinkFactor < currentVerts)
                || (currentIdx > policy.minIndices && neededIndices * policy.shrinkFactor < currentIdx));
        if (needsGrow || needsShrink) {
            const int growVerts =
                policy.growthDivisor > 0 ? neededVertices + neededVertices / policy.growthDivisor : neededVertices;
            const int growIdx =
                policy.growthDivisor > 0 ? neededIndices + neededIndices / policy.growthDivisor : neededIndices;
            const int capVerts = std::max(policy.minVertices, growVerts);
            const int capIdx = std::max(policy.minIndices, growIdx);
            geometry->allocate(capVerts, capIdx);
            std::memset(geometry->vertexData(), 0, size_t(capVerts) * sizeof(GlyphVertex));
            std::memset(geometry->indexData(), 0, size_t(capIdx) * sizeof(quint32));
            m_usedIndices = 0;
        }
    } else {
        geometry->allocate(neededVertices, neededIndices);
        m_usedIndices = 0;
    }

    return {static_cast<GlyphVertex *>(geometry->vertexData()), geometry->indexDataAsUInt(), added};
}

bool GlyphMeshNode::syncMaterial(GlyphMaterial *material)
{
    const quint64 revision = material->revision();
    const bool swapped = m_geometryNode->material() != material;
    if (swapped) {
        m_geometryNode->setMaterial(material);
    }
    const bool changed = swapped || m_appliedMaterialRevision != revision;
    m_appliedMaterialRevision = revision;
    return changed;
}

void GlyphMeshNode::endHardwareWrite(QSGNode *parent, const HardwareWriteTarget &target, int writtenIndices,
                                     GlyphMaterialPool &materials, QSGRendererInterface::GraphicsApi api,
                                     bool blinkVisible)
{
    if (!target || !m_geometryNode || !m_atlas) return;
    if (writtenIndices <= 0) {
        clear();
        return;
    }

    QSGGeometry *geometry = m_geometryNode->geometry();
    if (writtenIndices < m_usedIndices) {
        // Zero newly-unused trailing indices into degenerate (0,0,0) triangles.
        std::memset(geometry->indexDataAsUInt() + writtenIndices, 0,
                    size_t(m_usedIndices - writtenIndices) * sizeof(quint32));
    }
    m_usedIndices = writtenIndices;
    geometry->markVertexDataDirty();
    geometry->markIndexDataDirty();

    GlyphMaterialPool::Entry &atlasMat = materials.materialFor(m_atlas, api, blinkVisible);
    if (!atlasMat.material) {
        clear();
        return;
    }
    atlasMat.material->setBlinkVisible(blinkVisible);
    const bool materialChanged = syncMaterial(atlasMat.material.get());
    if (target.added) {
        if (parent) {
            parent->appendChildNode(m_geometryNode);
        } else {
            clear();
        }
    } else {
        QSGNode::DirtyState dirty = QSGNode::DirtyGeometry;
        if (materialChanged) dirty |= QSGNode::DirtyMaterial;
        m_geometryNode->markDirty(dirty);
    }
}

void GlyphMeshNode::syncSoftware(QSGNode *parent, const std::shared_ptr<const GlyphAtlas> &atlas,
                                 const QVector<GlyphVertex> &vertices, const QVector<quint32> &indices,
                                 GlyphMaterialPool &materials, QSGRendererInterface::GraphicsApi api,
                                 QQuickWindow *window, qreal dpr, bool blinkVisible, const QRectF &clipRect)
{
    if (!parent || !atlas || vertices.isEmpty() || indices.isEmpty()) {
        clear();
        return;
    }

    clearGeometryNode();
    m_atlas = atlas;

    GlyphMaterialPool::Entry &atlasMat = materials.materialFor(atlas, api, blinkVisible);
    QRectF bounds;
    const QImage image = atlasMat.rasterizer
        ? atlasMat.rasterizer->paint(vertices, indices, dpr, &bounds, blinkVisible, clipRect)
        : QImage();
    std::unique_ptr<QSGTexture> texture(image.isNull() || !window ? nullptr : window->createTextureFromImage(image));
    if (!texture) {
        clearImageNode();
        return;
    }

    const bool added = !m_imageNode;
    if (added) {
        m_imageNode = new QSGSimpleTextureNode;
        m_imageNode->setOwnsTexture(false);
        m_imageNode->setFiltering(QSGTexture::Nearest);
    }
    m_imageNode->setTexture(texture.get());
    m_imageNode->setRect(bounds);
    if (added) {
        parent->appendChildNode(m_imageNode);
    }
    m_imageTexture = std::move(texture);
}

void GlyphMeshNode::syncBatch(QSGNode *parent, const std::shared_ptr<const GlyphAtlas> &atlas,
                              const QVector<GlyphVertex> &vertices, const QVector<quint32> &indices,
                              GlyphMaterialPool &materials, QSGRendererInterface::GraphicsApi api, QQuickWindow *window,
                              qreal dpr, bool blinkVisible, const QRectF &softwareClip)
{
    if (!parent || !atlas || vertices.isEmpty() || indices.isEmpty()) {
        clear();
        return;
    }
    if (api == QSGRendererInterface::Software) {
        syncSoftware(parent, atlas, vertices, indices, materials, api, window, dpr, blinkVisible, softwareClip);
        return;
    }
    const HardwareWriteTarget target = beginHardwareWrite(parent, atlas, int(vertices.size()), int(indices.size()));
    if (!target) return;
    std::memcpy(target.vertices, vertices.constData(), size_t(vertices.size()) * sizeof(GlyphVertex));
    std::memcpy(target.indices, indices.constData(), size_t(indices.size()) * sizeof(quint32));
    endHardwareWrite(parent, target, int(indices.size()), materials, api, blinkVisible);
}

void GlyphMeshNode::setBlinkVisible(GlyphMaterialPool &materials, QSGRendererInterface::GraphicsApi api,
                                    bool blinkVisible)
{
    if (!m_atlas || !m_geometryNode) return;
    GlyphMaterialPool::Entry &atlasMat = materials.materialFor(m_atlas, api, blinkVisible);
    if (!atlasMat.material) return;
    atlasMat.material->setBlinkVisible(blinkVisible);
    if (syncMaterial(atlasMat.material.get())) {
        m_geometryNode->markDirty(QSGNode::DirtyMaterial);
    }
}

} // namespace span::graphics
