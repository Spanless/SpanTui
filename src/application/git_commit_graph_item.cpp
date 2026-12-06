#include "application/git_commit_graph_item.h"

#include "graphics/scene_graph_mesh.h"

#include <QImage>
#include <QMatrix4x4>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QQuickWindow>
#include <QSGClipNode>
#include <QSGGeometry>
#include <QSGRendererInterface>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QSGTransformNode>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <memory>

namespace {

constexpr qreal kLanePitchMax = 14.0;
constexpr qreal kLanePitchMin = 7.0;
constexpr qreal kGraphPad = 12.0;
constexpr qreal kNodeRadius = 3.5;
constexpr qreal kNodeHotDelta = 1.0;
constexpr qreal kNodeGap = 1.5;
constexpr qreal kHeadRingGap = 2.5;
constexpr qreal kMinLineWidth = 1.5;
constexpr qreal kPathLineWidthScale = 1.35;
constexpr qreal kMinDpr = 1.0;
constexpr qreal kEpsilon = 1e-4;
constexpr qreal kMaxMiter = 2.0;
constexpr qreal kMinMiterDot = 0.5;
constexpr qreal kTwoPi = 6.28318530717958647692;
constexpr int kBufferRows = 16;
constexpr int kCurveSteps = 12;
constexpr int kCircleSegments = 20;
constexpr int kRingSegments = 24;

const QString kFieldHash = QStringLiteral("hash");
const QString kFieldParents = QStringLiteral("parents");
const QString kFieldLaneCount = QStringLiteral("laneCount");
const QString kFieldNodeLane = QStringLiteral("nodeLane");
const QString kFieldNodeColor = QStringLiteral("nodeColor");
const QString kFieldGraphSegments = QStringLiteral("graphSegments");
const QString kFieldDecorations = QStringLiteral("decorations");
const QString kFieldHead = QStringLiteral("head");
const QString kFieldKind = QStringLiteral("kind");
const QString kFieldFrom = QStringLiteral("from");
const QString kFieldTo = QStringLiteral("to");
const QString kFieldTarget = QStringLiteral("target");
const QString kFieldColor = QStringLiteral("color");
const QString kKindIn = QStringLiteral("in");
const QString kKindOut = QStringLiteral("out");

constexpr QRgb kFallbackRgb = 0xff78a9e6;
constexpr qreal kByteScale = 255.0;
constexpr long kMaxByte = 255L;
constexpr qreal kMinMergeRadius = 0.5;
constexpr qreal kHalf = 0.5;
constexpr qreal kCubicWeight = 3.0;

qreal safeDpr(qreal value)
{
    return (std::isfinite(value) && value >= kMinDpr) ? value : kMinDpr;
}

qreal snapToGrid(qreal value, qreal dpr)
{
    const qreal scale = safeDpr(dpr);
    return std::round(value * scale) / scale;
}

qreal snapSize(qreal value, qreal dpr)
{
    return std::max<qreal>(0.0, snapToGrid(value, dpr));
}

bool nearlyEqual(qreal a, qreal b)
{
    return std::abs(a - b) <= kEpsilon;
}

bool isHeadCommit(const QVariantMap &item)
{
    const QVariantList refs = item.value(kFieldDecorations).toList();
    for (const QVariant &entry : refs) {
        if (entry.toMap().value(kFieldHead).toBool()) return true;
    }
    return false;
}

struct Rgba8 {
    unsigned char r = 0;
    unsigned char g = 0;
    unsigned char b = 0;
    unsigned char a = 0;
};

constexpr Rgba8 kClearRgba{0, 0, 0, 0};

Rgba8 premultiply(const QColor &color, qreal opacity)
{
    const qreal alpha = std::clamp(color.alphaF() * opacity, 0.0, 1.0);
    const auto byte = [](qreal v) -> unsigned char {
        return static_cast<unsigned char>(std::clamp(std::lround(v * kByteScale), 0L, kMaxByte));
    };
    return {byte(color.redF() * alpha), byte(color.greenF() * alpha), byte(color.blueF() * alpha), byte(alpha)};
}

struct MeshBuilder {
    QVector<QSGGeometry::ColoredPoint2D> vertices;
    QVector<quint32> indices;

    quint32 addVertex(qreal x, qreal y, Rgba8 color)
    {
        const quint32 idx = static_cast<quint32>(vertices.size());
        QSGGeometry::ColoredPoint2D v;
        v.set(float(x), float(y), color.r, color.g, color.b, color.a);
        vertices.push_back(v);
        return idx;
    }

    void addTri(quint32 a, quint32 b, quint32 c)
    {
        indices.push_back(a);
        indices.push_back(b);
        indices.push_back(c);
    }

    void addQuad(quint32 a, quint32 b, quint32 c, quint32 d)
    {
        addTri(a, b, c);
        addTri(a, c, d);
    }

    void appendPolyline(const QVector<QPointF> &pts, qreal strokeWidth, qreal dpr, Rgba8 solid)
    {
        const qsizetype count = pts.size();
        if (count < 2 || solid.a == 0) return;

        const qreal aa = 1.0 / safeDpr(dpr);
        const qreal innerHalf = std::max<qreal>(0.0, strokeWidth * kHalf - aa * kHalf);
        const qreal outerHalf = strokeWidth * kHalf + aa * kHalf;

        QVector<QPointF> segNormals;
        segNormals.reserve(count - 1);
        for (qsizetype i = 0; i + 1 < count; ++i) {
            const qreal dx = pts[i + 1].x() - pts[i].x();
            const qreal dy = pts[i + 1].y() - pts[i].y();
            const qreal len = std::hypot(dx, dy);
            if (len > kEpsilon) {
                segNormals.push_back(QPointF(-dy / len, dx / len));
            } else {
                segNormals.push_back(segNormals.isEmpty() ? QPointF(1.0, 0.0) : segNormals.back());
            }
        }

        const quint32 base = static_cast<quint32>(vertices.size());
        for (qsizetype i = 0; i < count; ++i) {
            QPointF normal;
            qreal miter = 1.0;
            if (i == 0) {
                normal = segNormals.first();
            } else if (i == count - 1) {
                normal = segNormals.last();
            } else {
                const QPointF &n0 = segNormals[i - 1];
                const QPointF &n1 = segNormals[i];
                const qreal sx = n0.x() + n1.x();
                const qreal sy = n0.y() + n1.y();
                const qreal slen = std::hypot(sx, sy);
                if (slen > kEpsilon) {
                    normal = QPointF(sx / slen, sy / slen);
                    const qreal dot = std::max(kMinMiterDot, normal.x() * n1.x() + normal.y() * n1.y());
                    miter = std::min(kMaxMiter, 1.0 / dot);
                } else {
                    normal = n1;
                }
            }
            const qreal ox = normal.x() * outerHalf * miter;
            const qreal oy = normal.y() * outerHalf * miter;
            const qreal ix = normal.x() * innerHalf * miter;
            const qreal iy = normal.y() * innerHalf * miter;
            const QPointF &p = pts[i];
            addVertex(p.x() + ox, p.y() + oy, kClearRgba);
            addVertex(p.x() + ix, p.y() + iy, solid);
            addVertex(p.x() - ix, p.y() - iy, solid);
            addVertex(p.x() - ox, p.y() - oy, kClearRgba);
        }

        for (qsizetype i = 0; i + 1 < count; ++i) {
            const quint32 r0 = base + static_cast<quint32>(i * 4);
            const quint32 r1 = r0 + 4;
            addQuad(r0 + 0, r0 + 1, r1 + 1, r1 + 0);
            addQuad(r0 + 1, r0 + 2, r1 + 2, r1 + 1);
            addQuad(r0 + 2, r0 + 3, r1 + 3, r1 + 2);
        }
    }

    void appendClippedPolyline(const QVector<QPointF> &pts, const QPointF &cutCenter, qreal cutRadius,
                               qreal strokeWidth, qreal dpr, Rgba8 solid)
    {
        if (pts.size() < 2 || solid.a == 0) return;
        const qreal r2 = cutRadius * cutRadius;
        QVector<QPointF> run;
        run.reserve(pts.size());
        const auto flush = [&]() {
            if (run.size() >= 2) appendPolyline(run, strokeWidth, dpr, solid);
            run.clear();
        };

        for (qsizetype i = 0; i + 1 < pts.size(); ++i) {
            const QPointF a = pts[i];
            const QPointF b = pts[i + 1];
            const QPointF d = b - a;
            const qreal aa = d.x() * d.x() + d.y() * d.y();
            if (aa < kEpsilon * kEpsilon) continue;
            const QPointF f = a - cutCenter;
            const qreal bb = 2.0 * (f.x() * d.x() + f.y() * d.y());
            const qreal cc = (f.x() * f.x() + f.y() * f.y()) - r2;
            const qreal disc = bb * bb - 4.0 * aa * cc;
            if (disc <= 0.0) {
                if (cc >= 0.0) {
                    if (run.isEmpty()) run.push_back(a);
                    run.push_back(b);
                } else {
                    flush();
                }
                continue;
            }
            const qreal root = std::sqrt(disc);
            const qreal t1 = (-bb - root) / (2.0 * aa);
            const qreal t2 = (-bb + root) / (2.0 * aa);
            if (t2 <= 0.0 || t1 >= 1.0) {
                if (run.isEmpty()) run.push_back(a);
                run.push_back(b);
            } else if (t1 <= 0.0 && t2 >= 1.0) {
                flush();
            } else {
                if (t1 > 0.0) {
                    if (run.isEmpty()) run.push_back(a);
                    run.push_back(a + d * t1);
                }
                flush();
                if (t2 < 1.0) {
                    run.push_back(a + d * t2);
                    run.push_back(b);
                }
            }
        }
        flush();
    }

    void appendFilledCircle(qreal cx, qreal cy, qreal radius, qreal dpr, Rgba8 solid)
    {
        if (radius <= 0.0 || solid.a == 0) return;
        const qreal aa = 1.0 / safeDpr(dpr);
        const qreal innerR = std::max<qreal>(0.0, radius - aa * kHalf);
        const qreal outerR = radius + aa * kHalf;

        const quint32 centerIdx = addVertex(cx, cy, solid);
        const quint32 inBase = static_cast<quint32>(vertices.size());
        for (int i = 0; i < kCircleSegments; ++i) {
            const qreal angle = kTwoPi * qreal(i) / qreal(kCircleSegments);
            addVertex(cx + std::cos(angle) * innerR, cy + std::sin(angle) * innerR, solid);
        }
        const quint32 outBase = static_cast<quint32>(vertices.size());
        for (int i = 0; i < kCircleSegments; ++i) {
            const qreal angle = kTwoPi * qreal(i) / qreal(kCircleSegments);
            addVertex(cx + std::cos(angle) * outerR, cy + std::sin(angle) * outerR, kClearRgba);
        }
        for (int i = 0; i < kCircleSegments; ++i) {
            const quint32 next = static_cast<quint32>((i + 1) % kCircleSegments);
            const quint32 cur = static_cast<quint32>(i);
            addTri(centerIdx, inBase + cur, inBase + next);
            addQuad(inBase + cur, outBase + cur, outBase + next, inBase + next);
        }
    }

    void appendStrokedRing(qreal cx, qreal cy, qreal radius, qreal strokeWidth, qreal dpr, Rgba8 solid)
    {
        if (radius <= 0.0 || strokeWidth <= 0.0 || solid.a == 0) return;
        const qreal aa = 1.0 / safeDpr(dpr);
        const qreal halfW = strokeWidth * kHalf;
        const qreal rOutOuter = radius + halfW + aa * kHalf;
        const qreal rOutInner = std::max<qreal>(0.0, radius + halfW - aa * kHalf);
        const qreal rInInner = std::clamp(radius - halfW + aa * kHalf, 0.0, rOutInner);
        const qreal rInOuter = std::max<qreal>(0.0, radius - halfW - aa * kHalf);

        const quint32 base = static_cast<quint32>(vertices.size());
        for (int i = 0; i < kRingSegments; ++i) {
            const qreal angle = kTwoPi * qreal(i) / qreal(kRingSegments);
            const qreal c = std::cos(angle);
            const qreal s = std::sin(angle);
            addVertex(cx + c * rInOuter, cy + s * rInOuter, kClearRgba);
            addVertex(cx + c * rInInner, cy + s * rInInner, solid);
            addVertex(cx + c * rOutInner, cy + s * rOutInner, solid);
            addVertex(cx + c * rOutOuter, cy + s * rOutOuter, kClearRgba);
        }
        for (int i = 0; i < kRingSegments; ++i) {
            const quint32 r0 = base + static_cast<quint32>(i * 4);
            const quint32 r1 = base + static_cast<quint32>(((i + 1) % kRingSegments) * 4);
            addQuad(r0 + 0, r0 + 1, r1 + 1, r1 + 0);
            addQuad(r0 + 1, r0 + 2, r1 + 2, r1 + 1);
            addQuad(r0 + 2, r0 + 3, r1 + 3, r1 + 2);
        }
    }
};

void appendCurvePoints(QVector<QPointF> &out, qreal x0, qreal y0, qreal x1, qreal y1)
{
    if (out.isEmpty()) out.push_back(QPointF(x0, y0));
    if (nearlyEqual(x0, x1)) {
        out.push_back(QPointF(x1, y1));
        return;
    }
    const qreal dy = (y1 - y0) * kHalf;
    const qreal c1y = y0 + dy;
    const qreal c2y = y1 - dy;
    for (int step = 1; step <= kCurveSteps; ++step) {
        const qreal t = qreal(step) / qreal(kCurveSteps);
        const qreal u = 1.0 - t;
        const qreal u2 = u * u;
        const qreal t2 = t * t;
        const qreal x = (u2 * u + kCubicWeight * u2 * t) * x0 + (kCubicWeight * u * t2 + t2 * t) * x1;
        const qreal y = u2 * u * y0 + kCubicWeight * u2 * t * c1y + kCubicWeight * u * t2 * c2y + t2 * t * y1;
        out.push_back(QPointF(x, y));
    }
}

void addPainterCurve(QPainterPath &path, qreal x0, qreal y0, qreal x1, qreal y1)
{
    path.moveTo(x0, y0);
    if (nearlyEqual(x0, x1)) {
        path.lineTo(x1, y1);
        return;
    }
    const qreal dy = (y1 - y0) * kHalf;
    path.cubicTo(x0, y0 + dy, x1, y1 - dy, x1, y1);
}

class GraphHardwareNode final : public QSGClipNode {
public:
    GraphHardwareNode()
    {
        setIsRectangular(true);
        transformNode = new QSGTransformNode;
        appendChildNode(transformNode);
    }

    QSGTransformNode *transformNode = nullptr;
    span::graphics::ColoredMeshNode meshNode;
    QRectF lastClip;
    qreal lastScrollY = 0.0;
    qreal builtOriginY = 0.0;
    int builtFirstRow = -1;
    int builtLastRow = -1;
    bool hasGeometry = false;
};

class GraphSoftwareNode final : public QSGSimpleTextureNode {
public:
    GraphSoftwareNode()
    {
        setOwnsTexture(true);
        setFiltering(QSGTexture::Nearest);
    }

    qreal lastScrollY = 0.0;
    qreal lastWidth = 0.0;
    qreal lastHeight = 0.0;
    qreal lastDpr = 0.0;
};

} // namespace

GitCommitGraphItem::GitCommitGraphItem(QQuickItem *parent) : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
    recomputeMetrics();
}

GitCommitGraphItem::~GitCommitGraphItem()
{
    disconnectSource();
    disconnectProxy();
}

void GitCommitGraphItem::disconnectProxy()
{
    for (const QMetaObject::Connection &conn : m_proxyConnections) QObject::disconnect(conn);
    m_proxyConnections.clear();
}

void GitCommitGraphItem::disconnectSource()
{
    for (const QMetaObject::Connection &conn : m_sourceConnections) QObject::disconnect(conn);
    m_sourceConnections.clear();
}

void GitCommitGraphItem::setModel(GitHistoryFilterModel *model)
{
    if (m_model == model) return;
    disconnectSource();
    disconnectProxy();
    m_model = model;
    if (m_model) {
        m_proxyConnections.push_back(connect(m_model, &GitHistoryFilterModel::sourceHistoryChanged, this,
                                             &GitCommitGraphItem::attachSourceHistory));
        m_proxyConnections.push_back(
            connect(m_model, &GitHistoryFilterModel::queryChanged, this, &GitCommitGraphItem::handleFilteringChanged));
        const auto onProxyChanged = [this]() {
            updateHoverState();
            markGeometryDirty();
        };
        m_proxyConnections.push_back(connect(m_model, &QAbstractItemModel::rowsInserted, this, onProxyChanged));
        m_proxyConnections.push_back(connect(m_model, &QAbstractItemModel::rowsRemoved, this, onProxyChanged));
        m_proxyConnections.push_back(connect(m_model, &QAbstractItemModel::modelReset, this, onProxyChanged));
        m_proxyConnections.push_back(connect(m_model, &QAbstractItemModel::layoutChanged, this, onProxyChanged));
        m_proxyConnections.push_back(connect(m_model, &QAbstractItemModel::dataChanged, this, onProxyChanged));
    }
    attachSourceHistory();
    emit modelChanged();
}

void GitCommitGraphItem::attachSourceHistory()
{
    disconnectSource();
    m_sourceHistory = m_model ? m_model->sourceHistory() : nullptr;
    if (m_sourceHistory) {
        m_sourceConnections.push_back(connect(
            m_sourceHistory, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex &, int first, int last) {
                if (!isVisible()) {
                    m_indexDirty = true;
                    return;
                }
                if (!m_indexDirty && first == m_hashByRow.size() && last + 1 == m_sourceHistory->count()) {
                    indexSourceRows(first, last);
                } else {
                    rebuildIndex();
                }
            }));
        const auto onSourceReset = [this]() {
            if (!isVisible()) {
                m_indexDirty = true;
                return;
            }
            rebuildIndex();
        };
        m_sourceConnections.push_back(connect(m_sourceHistory, &QAbstractItemModel::rowsRemoved, this, onSourceReset));
        m_sourceConnections.push_back(connect(m_sourceHistory, &QAbstractItemModel::rowsMoved, this, onSourceReset));
        m_sourceConnections.push_back(connect(m_sourceHistory, &QAbstractItemModel::modelReset, this, onSourceReset));
        m_sourceConnections.push_back(
            connect(m_sourceHistory, &QAbstractItemModel::dataChanged, this,
                    [this](const QModelIndex &topLeft, const QModelIndex &bottomRight, const QList<int> &) {
                        if (!isVisible()) {
                            m_indexDirty = true;
                            return;
                        }
                        if (!topLeft.isValid() || !bottomRight.isValid()) {
                            rebuildIndex();
                            return;
                        }
                        updateSourceRows(topLeft.row(), bottomRight.row());
                    }));
    }
    if (isVisible()) {
        rebuildIndex();
    } else {
        m_indexDirty = true;
    }
}

void GitCommitGraphItem::handleFilteringChanged()
{
    recomputeMetrics();
    updateHoverState();
    rebuildPath();
    markGeometryDirty();
}

void GitCommitGraphItem::setSelectedHash(const QString &hash)
{
    if (m_selectedHash == hash) return;
    m_selectedHash = hash;
    emit selectedHashChanged();
    if (isVisible()) {
        rebuildPath();
        markGeometryDirty();
    }
}

void GitCommitGraphItem::setScrollY(qreal y)
{
    if (nearlyEqual(m_scrollY, y)) return;
    m_scrollY = y;
    emit scrollYChanged();
    if (!isVisible()) return;
    if (m_hoverActive) updateHoverState();
    update();
}

void GitCommitGraphItem::setRowHeight(qreal height)
{
    const qreal clamped = std::max<qreal>(1.0, height);
    if (nearlyEqual(m_rowHeight, clamped)) return;
    m_rowHeight = clamped;
    emit layoutChanged();
    if (m_hoverActive) updateHoverState();
    markGeometryDirty();
}

void GitCommitGraphItem::setDevicePixelRatio(qreal dpr)
{
    const qreal safe = safeDpr(dpr);
    if (nearlyEqual(m_devicePixelRatio, safe)) return;
    m_devicePixelRatio = safe;
    emit layoutChanged();
    recomputeMetrics();
    markGeometryDirty();
}

void GitCommitGraphItem::setPalette(const QVariantList &palette)
{
    if (m_paletteVariants == palette) return;
    m_paletteVariants = palette;
    m_palette.clear();
    m_palette.reserve(palette.size());
    for (const QVariant &entry : palette) {
        QColor color = entry.value<QColor>();
        if (!color.isValid()) color = QColor::fromString(entry.toString());
        m_palette.push_back(color.isValid() ? color : QColor::fromRgb(kFallbackRgb));
    }
    emit appearanceChanged();
    markGeometryDirty();
}

void GitCommitGraphItem::setFadeSegment(qreal fade)
{
    const qreal clamped = std::clamp(fade, 0.0, 1.0);
    if (nearlyEqual(m_fadeSegment, clamped)) return;
    m_fadeSegment = clamped;
    emit appearanceChanged();
    markGeometryDirty();
}

void GitCommitGraphItem::setFadeNode(qreal fade)
{
    const qreal clamped = std::clamp(fade, 0.0, 1.0);
    if (nearlyEqual(m_fadeNode, clamped)) return;
    m_fadeNode = clamped;
    emit appearanceChanged();
    markGeometryDirty();
}

void GitCommitGraphItem::setGraphMaxWidth(qreal maxWidth)
{
    const qreal clamped = std::max(kGraphPad * 2.0, maxWidth);
    if (nearlyEqual(m_graphMaxWidth, clamped)) return;
    m_graphMaxWidth = clamped;
    emit layoutChanged();
    recomputeMetrics();
}

void GitCommitGraphItem::setHoverActive(bool active)
{
    if (m_hoverActive == active) return;
    m_hoverActive = active;
    emit hoverChanged();
    updateHoverState();
}

void GitCommitGraphItem::setHoverPosition(const QPointF &position)
{
    if (nearlyEqual(m_hoverPosition.x(), position.x()) && nearlyEqual(m_hoverPosition.y(), position.y())) return;
    m_hoverPosition = position;
    emit hoverChanged();
    if (m_hoverActive) updateHoverState();
}

qreal GitCommitGraphItem::laneX(int lane) const
{
    return snapToGrid(kGraphPad + qreal(lane) * m_lanePitch, m_devicePixelRatio);
}

int GitCommitGraphItem::graphLanes() const
{
    const bool filtering = m_model && m_model->filtering();
    return filtering ? 1 : std::max(1, m_laneMax);
}

QColor GitCommitGraphItem::colorForSlot(int slot) const
{
    if (m_palette.isEmpty()) return QColor::fromRgb(kFallbackRgb);
    const int idx = std::abs(slot) % int(m_palette.size());
    return m_palette.at(idx);
}

void GitCommitGraphItem::indexSourceRows(int first, int last)
{
    if (!m_sourceHistory) return;
    const int clampedLast = std::min(last, m_sourceHistory->count() - 1);
    const int start = std::max(0, first);
    if (start > clampedLast) return;
    m_hashByRow.reserve(clampedLast + 1);
    m_laneCountByRow.reserve(clampedLast + 1);
    int lanes = m_laneMax;
    for (int i = start; i <= clampedLast; ++i) {
        const QVariantMap item = m_sourceHistory->itemAt(i);
        const QString hash = item.value(kFieldHash).toString();
        const int laneCount = std::max(1, item.value(kFieldLaneCount, 1).toInt());
        m_hashByRow.push_back(hash);
        m_laneCountByRow.push_back(laneCount);
        if (!hash.isEmpty()) {
            m_rowOfHash.insert(hash, i);
            const QStringList parents = item.value(kFieldParents).toStringList();
            if (!parents.isEmpty()) m_firstParentOf.insert(hash, parents.first());
        }
        lanes = std::max(lanes, laneCount);
    }
    const bool lanesChanged = lanes != m_laneMax;
    m_laneMax = lanes;
    m_indexDirty = false;
    if (!recomputeMetrics() && lanesChanged) emit metricsChanged();
    updateHoverState();
    rebuildPath();
    markGeometryDirty();
}

void GitCommitGraphItem::updateSourceRows(int first, int last)
{
    if (!m_sourceHistory) return;
    const int count = m_sourceHistory->count();
    if (m_indexDirty || m_hashByRow.size() != count || m_laneCountByRow.size() != count) {
        rebuildIndex();
        return;
    }
    const int start = std::max(0, first);
    const int end = std::min(last, count - 1);
    if (start > end) return;

    const int previousLaneMax = m_laneMax;
    bool mayHaveLoweredMax = false;
    for (int i = start; i <= end; ++i) {
        const QVariantMap item = m_sourceHistory->itemAt(i);
        const QString nextHash = item.value(kFieldHash).toString();
        const QString &oldHash = m_hashByRow.at(i);
        if (oldHash != nextHash) {
            if (!oldHash.isEmpty() && m_rowOfHash.value(oldHash, -1) == i) {
                m_rowOfHash.remove(oldHash);
                m_firstParentOf.remove(oldHash);
            }
            m_hashByRow[i] = nextHash;
        }
        if (!nextHash.isEmpty()) {
            m_rowOfHash.insert(nextHash, i);
            const QStringList parents = item.value(kFieldParents).toStringList();
            if (!parents.isEmpty())
                m_firstParentOf.insert(nextHash, parents.first());
            else
                m_firstParentOf.remove(nextHash);
        }
        const int oldLanes = m_laneCountByRow.at(i);
        const int nextLanes = std::max(1, item.value(kFieldLaneCount, 1).toInt());
        m_laneCountByRow[i] = nextLanes;
        if (oldLanes == previousLaneMax && nextLanes < previousLaneMax) mayHaveLoweredMax = true;
        m_laneMax = std::max(m_laneMax, nextLanes);
    }

    if (mayHaveLoweredMax && m_laneMax == previousLaneMax) {
        int rescanned = 1;
        for (int laneCount : m_laneCountByRow) rescanned = std::max(rescanned, laneCount);
        m_laneMax = rescanned;
    }
    if (!recomputeMetrics() && m_laneMax != previousLaneMax) emit metricsChanged();
    updateHoverState();
    rebuildPath();
    markGeometryDirty();
}

void GitCommitGraphItem::rebuildIndex()
{
    m_rowOfHash.clear();
    m_firstParentOf.clear();
    m_hashByRow.clear();
    m_laneCountByRow.clear();
    const int previousLaneMax = m_laneMax;
    m_laneMax = 1;
    if (m_sourceHistory && m_sourceHistory->count() > 0) {
        const int count = m_sourceHistory->count();
        m_rowOfHash.reserve(count);
        m_firstParentOf.reserve(count);
        m_hashByRow.reserve(count);
        m_laneCountByRow.reserve(count);
        for (int i = 0; i < count; ++i) {
            const QVariantMap item = m_sourceHistory->itemAt(i);
            const QString hash = item.value(kFieldHash).toString();
            const int laneCount = std::max(1, item.value(kFieldLaneCount, 1).toInt());
            m_hashByRow.push_back(hash);
            m_laneCountByRow.push_back(laneCount);
            if (!hash.isEmpty()) {
                m_rowOfHash.insert(hash, i);
                const QStringList parents = item.value(kFieldParents).toStringList();
                if (!parents.isEmpty()) m_firstParentOf.insert(hash, parents.first());
            }
            m_laneMax = std::max(m_laneMax, laneCount);
        }
    }
    m_indexDirty = false;
    if (!recomputeMetrics() && m_laneMax != previousLaneMax) emit metricsChanged();
    updateHoverState();
    rebuildPath();
    markGeometryDirty();
}

bool GitCommitGraphItem::recomputeMetrics()
{
    const int lanes = graphLanes();
    const qreal dpr = safeDpr(m_devicePixelRatio);
    const qreal maxW = std::max(kGraphPad * 2.0, m_graphMaxWidth);
    const qreal nextPitch = lanes <= 1
        ? kLanePitchMax
        : std::clamp((maxW - kGraphPad * 2.0) / qreal(lanes - 1), kLanePitchMin, kLanePitchMax);
    const qreal nextWidth = snapSize(std::min(maxW, kGraphPad * 2.0 + qreal(lanes - 1) * nextPitch), dpr);
    if (!nearlyEqual(nextPitch, m_lanePitch) || !nearlyEqual(nextWidth, m_graphWidth)) {
        m_lanePitch = nextPitch;
        m_graphWidth = nextWidth;
        emit metricsChanged();
        markGeometryDirty();
        return true;
    }
    return false;
}

void GitCommitGraphItem::updateHoverState()
{
    QString nextHash;
    int nextHotRow = -1;
    if (m_hoverActive && m_model && m_model->count() > 0 && m_rowHeight > 0.0) {
        const int row = static_cast<int>(std::floor((m_hoverPosition.y() + m_scrollY) / m_rowHeight));
        if (row >= 0 && row < m_model->count()) {
            const QVariantMap item = m_model->itemAt(row);
            nextHash = item.value(kFieldHash).toString();
            const bool filtering = m_model->filtering();
            const qreal nodeX = filtering ? laneX(0) : laneX(item.value(kFieldNodeLane).toInt());
            if (std::abs(m_hoverPosition.x() - nodeX) <= kNodeRadius + kLanePitchMin) nextHotRow = row;
        }
    }
    const bool hashChanged = nextHash != m_hoveredHash;
    const bool hotChanged = nextHotRow != m_hotRow;
    if (!hashChanged && !hotChanged) return;
    m_hoveredHash = nextHash;
    m_hotRow = nextHotRow;
    if (hashChanged) {
        rebuildPath();
        emit hoveredHashChanged();
    }
    markGeometryDirty();
}

void GitCommitGraphItem::rebuildPath()
{
    m_pathRows.clear();
    const bool filtering = m_model && m_model->filtering();
    const QString &head = !m_hoveredHash.isEmpty() ? m_hoveredHash : m_selectedHash;
    if (filtering || head.isEmpty() || !m_rowOfHash.contains(head)) {
        m_pathActive = false;
        return;
    }
    m_pathRows.insert(head, -1);
    QString hash = head;
    for (;;) {
        const auto parentIt = m_firstParentOf.constFind(hash);
        if (parentIt == m_firstParentOf.cend()) break;
        const QString &parent = parentIt.value();
        if (parent.isEmpty() || m_pathRows.contains(parent)) break;
        m_pathRows.insert(parent, m_rowOfHash.value(hash));
        if (!m_rowOfHash.contains(parent)) break;
        hash = parent;
    }
    m_pathActive = m_pathRows.contains(head);
}

void GitCommitGraphItem::markGeometryDirty()
{
    m_geometryDirty = true;
    if (isVisible()) update();
}

bool GitCommitGraphItem::segmentOnPath(const QString &kind, const QString &target, int row, const QString &itemHash,
                                       const QString &firstParent) const
{
    if (kind == kKindIn) {
        const auto it = m_pathRows.constFind(itemHash);
        return it != m_pathRows.cend() && it.value() >= 0;
    }
    if (kind == kKindOut) return m_pathRows.contains(itemHash) && firstParent == target;
    const auto it = m_pathRows.constFind(target);
    return it != m_pathRows.cend() && it.value() >= 0 && it.value() < row;
}

void GitCommitGraphItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (!nearlyEqual(newGeometry.width(), oldGeometry.width())
        || !nearlyEqual(newGeometry.height(), oldGeometry.height())) {
        markGeometryDirty();
    }
}

void GitCommitGraphItem::itemChange(ItemChange change, const ItemChangeData &value)
{
    QQuickItem::itemChange(change, value);
    if (change == ItemVisibleHasChanged && value.boolValue) {
        if (m_indexDirty) {
            rebuildIndex();
        } else {
            updateHoverState();
            rebuildPath();
            markGeometryDirty();
        }
    }
}

QSGNode *GitCommitGraphItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    QQuickWindow *win = window();
    if (!win || width() <= 0.0 || height() <= 0.0 || !m_model || m_model->count() == 0 || m_rowHeight <= 0.0) {
        delete oldNode;
        return nullptr;
    }

    const qreal dpr = safeDpr(m_devicePixelRatio);
    const qreal hairline = 1.0 / dpr;
    const qreal lineWidth = std::max(kMinLineWidth, hairline * 2.0);
    const qreal pathLineWidth = lineWidth * kPathLineWidthScale;
    const bool filtering = m_model->filtering();
    const int totalRows = m_model->count();
    const int firstVisible = std::clamp(static_cast<int>(std::floor(m_scrollY / m_rowHeight)), 0, totalRows - 1);
    const int lastVisible =
        std::clamp(static_cast<int>(std::ceil((m_scrollY + height()) / m_rowHeight)), firstVisible, totalRows - 1);

    const bool software = win->rendererInterface()->graphicsApi() == QSGRendererInterface::Software;
    if (software) {
        auto *node = dynamic_cast<GraphSoftwareNode *>(oldNode);
        if (!node) {
            delete oldNode;
            node = new GraphSoftwareNode;
        }
        const bool needPaint = m_geometryDirty || !node->texture() || !nearlyEqual(node->lastScrollY, m_scrollY)
            || !nearlyEqual(node->lastWidth, width()) || !nearlyEqual(node->lastHeight, height())
            || !nearlyEqual(node->lastDpr, dpr);
        if (!needPaint) return node;

        const int pixelW = std::max(1, static_cast<int>(std::ceil(width() * dpr)));
        const int pixelH = std::max(1, static_cast<int>(std::ceil(height() * dpr)));
        QImage image(pixelW, pixelH, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(dpr);
        image.fill(Qt::transparent);

        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const qreal softwareOriginY = qreal(firstVisible) * m_rowHeight;
        painter.translate(0.0, softwareOriginY - m_scrollY);

        for (int row = firstVisible; row <= lastVisible; ++row) {
            const QVariantMap item = m_model->itemAt(row);
            if (item.isEmpty()) continue;
            const QString hash = item.value(kFieldHash).toString();
            const QStringList parents = item.value(kFieldParents).toStringList();
            const QString firstParent = parents.isEmpty() ? QString() : parents.first();
            const qreal yTop = qreal(row - firstVisible) * m_rowHeight;
            const qreal yMid = yTop + m_rowHeight * kHalf;
            const qreal yBot = yTop + m_rowHeight;
            const qreal nodeX = filtering ? laneX(0) : laneX(item.value(kFieldNodeLane).toInt());

            if (!filtering) {
                const QVariantList segments = item.value(kFieldGraphSegments).toList();
                QVector<QVariantMap> pathSegments;
                const auto drawSeg = [&](const QVariantMap &seg, qreal penWidth, qreal opacity) {
                    const qreal fromX = laneX(seg.value(kFieldFrom).toInt());
                    const qreal toX = laneX(seg.value(kFieldTo).toInt());
                    const QString kind = seg.value(kFieldKind).toString();
                    QPen pen(colorForSlot(seg.value(kFieldColor).toInt()), penWidth, Qt::SolidLine, Qt::RoundCap);
                    painter.setOpacity(opacity);
                    painter.setPen(pen);
                    painter.setBrush(Qt::NoBrush);
                    QPainterPath path;
                    if (kind == kKindIn) {
                        addPainterCurve(path, fromX, yTop, toX, yMid);
                    } else if (kind == kKindOut) {
                        addPainterCurve(path, fromX, yMid, toX, yBot);
                    } else {
                        addPainterCurve(path, fromX, yTop, fromX, yMid);
                        addPainterCurve(path, fromX, yMid, toX, yBot);
                    }
                    painter.drawPath(path);
                };

                const qreal baseOpacity = m_pathActive ? m_fadeSegment : 1.0;
                for (const QVariant &entry : segments) {
                    const QVariantMap seg = entry.toMap();
                    if (m_pathActive
                        && segmentOnPath(seg.value(kFieldKind).toString(), seg.value(kFieldTarget).toString(), row,
                                         hash, firstParent)) {
                        pathSegments.push_back(seg);
                    } else {
                        drawSeg(seg, lineWidth, baseOpacity);
                    }
                }
                for (const QVariantMap &seg : pathSegments) drawSeg(seg, pathLineWidth, 1.0);
            }

            const bool selected = !hash.isEmpty() && hash == m_selectedHash;
            const bool hot = row == m_hotRow;
            const bool merge = parents.size() > 1;
            const bool head = isHeadCommit(item);
            const bool onPath = !m_pathActive || m_pathRows.contains(hash);
            const qreal r = kNodeRadius + ((selected || hot) ? kNodeHotDelta : 0.0);
            const qreal ringR = r + kHeadRingGap;
            const qreal cutoutR = head ? (ringR + lineWidth) : (r + kNodeGap);

            painter.setOpacity(1.0);
            painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::black);
            painter.drawEllipse(QPointF(nodeX, yMid), cutoutR, cutoutR);

            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            painter.setOpacity(onPath ? 1.0 : m_fadeNode);
            const QColor nodeColor = colorForSlot(item.value(kFieldNodeColor).toInt());
            if (merge) {
                painter.setPen(QPen(nodeColor, lineWidth));
                painter.setBrush(Qt::NoBrush);
                const qreal mergeR = std::max<qreal>(kMinMergeRadius, r - lineWidth * kHalf);
                painter.drawEllipse(QPointF(nodeX, yMid), mergeR, mergeR);
            } else {
                painter.setPen(Qt::NoPen);
                painter.setBrush(nodeColor);
                painter.drawEllipse(QPointF(nodeX, yMid), r, r);
            }
            if (head) {
                painter.setPen(QPen(nodeColor, lineWidth));
                painter.setBrush(Qt::NoBrush);
                painter.drawEllipse(QPointF(nodeX, yMid), ringR, ringR);
            }
        }
        painter.end();

        QSGTexture *tex = win->createTextureFromImage(image);
        if (!tex) {
            delete node;
            return nullptr;
        }
        node->setTexture(tex);
        node->setRect(0.0, 0.0, width(), height());
        node->lastScrollY = m_scrollY;
        node->lastWidth = width();
        node->lastHeight = height();
        node->lastDpr = dpr;
        m_geometryDirty = false;
        return node;
    }

    auto *node = dynamic_cast<GraphHardwareNode *>(oldNode);
    if (!node) {
        delete oldNode;
        node = new GraphHardwareNode;
    }

    const QRectF clipRect(0.0, 0.0, width(), height());
    if (node->lastClip != clipRect) {
        node->lastClip = clipRect;
        node->setClipRect(clipRect);
    }

    const bool needRebuild =
        m_geometryDirty || !node->hasGeometry || firstVisible < node->builtFirstRow || lastVisible > node->builtLastRow;
    if (needRebuild) {
        const int builtFirst = std::max(0, firstVisible - kBufferRows);
        const int builtLast = std::min(totalRows - 1, lastVisible + kBufferRows);
        const qreal originY = qreal(builtFirst) * m_rowHeight;

        MeshBuilder mesh;
        QVector<QPointF> polyline;
        polyline.reserve(kCurveSteps + 3);

        for (int row = builtFirst; row <= builtLast; ++row) {
            const QVariantMap item = m_model->itemAt(row);
            if (item.isEmpty()) continue;
            const QString hash = item.value(kFieldHash).toString();
            const QStringList parents = item.value(kFieldParents).toStringList();
            const QString firstParent = parents.isEmpty() ? QString() : parents.first();
            const qreal yTop = qreal(row - builtFirst) * m_rowHeight;
            const qreal yMid = yTop + m_rowHeight * kHalf;
            const qreal yBot = yTop + m_rowHeight;
            const qreal nodeX = filtering ? laneX(0) : laneX(item.value(kFieldNodeLane).toInt());

            const bool selected = !hash.isEmpty() && hash == m_selectedHash;
            const bool hot = row == m_hotRow;
            const bool merge = parents.size() > 1;
            const bool head = isHeadCommit(item);
            const bool onPath = !m_pathActive || m_pathRows.contains(hash);
            const qreal r = kNodeRadius + ((selected || hot) ? kNodeHotDelta : 0.0);
            const qreal ringR = r + kHeadRingGap;
            const qreal cutoutR = head ? (ringR + lineWidth) : (r + kNodeGap);
            const QPointF nodeCenter(nodeX, yMid);

            if (!filtering) {
                const QVariantList segments = item.value(kFieldGraphSegments).toList();
                QVector<QVariantMap> pathSegments;
                const auto emitSegment = [&](const QVariantMap &seg, qreal strokeW, qreal opacity) {
                    const qreal fromX = laneX(seg.value(kFieldFrom).toInt());
                    const qreal toX = laneX(seg.value(kFieldTo).toInt());
                    const QString kind = seg.value(kFieldKind).toString();
                    polyline.clear();
                    if (kind == kKindIn) {
                        appendCurvePoints(polyline, fromX, yTop, toX, yMid);
                    } else if (kind == kKindOut) {
                        appendCurvePoints(polyline, fromX, yMid, toX, yBot);
                    } else if (nearlyEqual(fromX, toX)) {
                        polyline.push_back(QPointF(fromX, yTop));
                        polyline.push_back(QPointF(toX, yBot));
                    } else {
                        polyline.push_back(QPointF(fromX, yTop));
                        polyline.push_back(QPointF(fromX, yMid));
                        appendCurvePoints(polyline, fromX, yMid, toX, yBot);
                    }
                    const Rgba8 color = premultiply(colorForSlot(seg.value(kFieldColor).toInt()), opacity);
                    mesh.appendClippedPolyline(polyline, nodeCenter, cutoutR, strokeW, dpr, color);
                };

                const qreal baseOpacity = m_pathActive ? m_fadeSegment : 1.0;
                for (const QVariant &entry : segments) {
                    const QVariantMap seg = entry.toMap();
                    if (m_pathActive
                        && segmentOnPath(seg.value(kFieldKind).toString(), seg.value(kFieldTarget).toString(), row,
                                         hash, firstParent)) {
                        pathSegments.push_back(seg);
                    } else {
                        emitSegment(seg, lineWidth, baseOpacity);
                    }
                }
                for (const QVariantMap &seg : pathSegments) emitSegment(seg, pathLineWidth, 1.0);
            }

            const Rgba8 nodeRgba =
                premultiply(colorForSlot(item.value(kFieldNodeColor).toInt()), onPath ? 1.0 : m_fadeNode);
            if (merge) {
                const qreal mergeR = std::max<qreal>(kMinMergeRadius, r - lineWidth * kHalf);
                mesh.appendStrokedRing(nodeX, yMid, mergeR, lineWidth, dpr, nodeRgba);
            } else {
                mesh.appendFilledCircle(nodeX, yMid, r, dpr, nodeRgba);
            }
            if (head) mesh.appendStrokedRing(nodeX, yMid, ringR, lineWidth, dpr, nodeRgba);
        }

        node->meshNode.sync(node->transformNode, mesh.vertices.constData(), int(mesh.vertices.size()),
                            mesh.indices.constData(), int(mesh.indices.size()));
        node->builtFirstRow = builtFirst;
        node->builtLastRow = builtLast;
        node->builtOriginY = originY;
        node->hasGeometry = true;
        m_geometryDirty = false;
    }

    if (needRebuild || !nearlyEqual(node->lastScrollY, m_scrollY)) {
        node->lastScrollY = m_scrollY;
        QMatrix4x4 mat;
        mat.translate(0.0f, float(node->builtOriginY - m_scrollY));
        node->transformNode->setMatrix(mat);
    }

    return node;
}
