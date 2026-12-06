#include "pixel_snap.h"

#include <QEvent>
#include <QHash>
#include <QMatrix4x4>
#include <QMetaMethod>
#include <QMetaProperty>
#include <QQuickWindow>
#include <QSet>
#include <QTransform>

#include <cmath>

namespace {

constexpr qreal kEpsilon = 1e-4;
constexpr qreal kUnitScale = 1.0;

qreal snapped(qreal value, qreal dpr)
{
    return std::round(value * dpr) / dpr;
}

bool nearlyEqual(qreal a, qreal b)
{
    return std::abs(a - b) < kEpsilon;
}

struct CachedSceneTransform {
    QTransform transform;
    bool ok = false;
};

CachedSceneTransform sceneTransformOf(QQuickItem *item, QHash<QQuickItem *, CachedSceneTransform> &cache)
{
    if (!item) return {QTransform(), false};
    if (const auto it = cache.constFind(item); it != cache.cend()) return it.value();

    QQuickItem *parent = item->parentItem();
    CachedSceneTransform result;
    if (!parent) {
        result.transform = item->itemTransform(nullptr, &result.ok);
    } else {
        const CachedSceneTransform parentToScene = sceneTransformOf(parent, cache);
        if (parentToScene.ok) {
            bool stepOk = false;
            const QTransform localToParent = item->itemTransform(parent, &stepOk);
            if (stepOk) {
                result.transform = localToParent * parentToScene.transform;
                result.ok = true;
            }
        }
    }
    cache.insert(item, result);
    return result;
}

} // namespace

namespace span::application::detail {

// Per-window dirty coordinator avoids walking every icon's ancestor chain on idle frames.
class PixelSnapCoordinator final : public QObject {
    Q_OBJECT

public:
    static QHash<QQuickWindow *, PixelSnapCoordinator *> &coordinators()
    {
        static QHash<QQuickWindow *, PixelSnapCoordinator *> map;
        return map;
    }

    static PixelSnapCoordinator *forWindow(QQuickWindow *window)
    {
        if (!window) return nullptr;
        auto &map = coordinators();
        if (auto *existing = map.value(window, nullptr)) return existing;
        auto *created = new PixelSnapCoordinator(window);
        map.insert(window, created);
        return created;
    }

    ~PixelSnapCoordinator() override
    {
        if (m_window) {
            m_window->removeEventFilter(this);
            coordinators().remove(m_window);
        }
        for (auto it = m_ancestors.begin(); it != m_ancestors.end(); ++it) {
            for (const QMetaObject::Connection &conn : it.value().connections) QObject::disconnect(conn);
        }
        m_ancestors.clear();
        m_transformToAncestor.clear();
        for (PixelSnap *snap : m_allSnaps) {
            snap->m_watchedAncestors.clear();
            snap->m_coordinator = nullptr;
            snap->m_dirty = false;
            snap->m_rechain = false;
        }
        m_allSnaps.clear();
    }

    void registerSnap(PixelSnap *snap)
    {
        if (!snap || m_allSnaps.contains(snap)) return;
        m_allSnaps.insert(snap);
        rebuildChain(snap);
    }

    void unregisterSnap(PixelSnap *snap)
    {
        if (!snap || !m_allSnaps.remove(snap)) return;
        detachChain(snap);
        snap->m_dirty = false;
        snap->m_rechain = false;
    }

    void markDirty(PixelSnap *snap)
    {
        if (!snap || snap->m_dirty || !m_allSnaps.contains(snap)) return;
        snap->m_dirty = true;
        m_dirtyQueue.push_back(snap);
    }

    void markRechain(PixelSnap *snap)
    {
        if (!snap || !m_allSnaps.contains(snap)) return;
        if (!snap->m_rechain) {
            snap->m_rechain = true;
            m_rechainQueue.push_back(snap);
        }
        markDirty(snap);
    }

    void markAllDirty()
    {
        for (PixelSnap *snap : m_allSnaps) markDirty(snap);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_window && event->type() == QEvent::DevicePixelRatioChange) markAllDirty();
        return QObject::eventFilter(watched, event);
    }

private slots:
    void onWatchedTransformChanged()
    {
        if (QQuickItem *ancestor = m_transformToAncestor.value(sender(), nullptr)) markSubscribersDirty(ancestor);
    }

private:
    struct AncestorWatch {
        QSet<PixelSnap *> subscribers;
        QVector<QMetaObject::Connection> connections;
        QVector<QPointer<QObject>> watchedTransforms;
    };

    explicit PixelSnapCoordinator(QQuickWindow *window) : QObject(window), m_window(window)
    {
        const int slotIdx = metaObject()->indexOfSlot("onWatchedTransformChanged()");
        m_transformChangedSlot = metaObject()->method(slotIdx);
        window->installEventFilter(this);
        // afterAnimating runs before scene-graph sync so snapped shifts land in the same frame.
        connect(window, &QQuickWindow::afterAnimating, this, &PixelSnapCoordinator::flush);
        connect(window, &QWindow::screenChanged, this, &PixelSnapCoordinator::markAllDirty);
    }

    void watchAncestor(QQuickItem *ancestor, PixelSnap *snap)
    {
        auto it = m_ancestors.find(ancestor);
        if (it == m_ancestors.end()) {
            AncestorWatch watch;
            watch.connections.push_back(
                connect(ancestor, &QQuickItem::xChanged, this, [this, ancestor]() { markSubscribersDirty(ancestor); }));
            watch.connections.push_back(
                connect(ancestor, &QQuickItem::yChanged, this, [this, ancestor]() { markSubscribersDirty(ancestor); }));
            watch.connections.push_back(connect(ancestor, &QQuickItem::scaleChanged, this,
                                                [this, ancestor]() { markSubscribersDirty(ancestor); }));
            watch.connections.push_back(connect(ancestor, &QQuickItem::rotationChanged, this,
                                                [this, ancestor]() { markSubscribersDirty(ancestor); }));
            watch.connections.push_back(connect(ancestor, &QQuickItem::widthChanged, this, [this, ancestor]() {
                if (!nearlyEqual(ancestor->scale(), kUnitScale) || !nearlyEqual(ancestor->rotation(), 0.0)) {
                    markSubscribersDirty(ancestor);
                }
            }));
            watch.connections.push_back(connect(ancestor, &QQuickItem::heightChanged, this, [this, ancestor]() {
                if (!nearlyEqual(ancestor->scale(), kUnitScale) || !nearlyEqual(ancestor->rotation(), 0.0)) {
                    markSubscribersDirty(ancestor);
                }
            }));
            watch.connections.push_back(connect(ancestor, &QQuickItem::parentChanged, this,
                                                [this, ancestor]() { markSubscribersRechain(ancestor); }));
            watch.connections.push_back(
                connect(ancestor, &QObject::destroyed, this, [this, ancestor]() { onAncestorDestroyed(ancestor); }));

            if (m_transformChangedSlot.isValid()) {
                for (QObject *child : ancestor->children()) {
                    auto *tr = qobject_cast<QQuickTransform *>(child);
                    if (!tr || qobject_cast<PixelSnap *>(tr)) continue;
                    m_transformToAncestor.insert(tr, ancestor);
                    watch.watchedTransforms.push_back(tr);
                    watch.connections.push_back(connect(tr, &QObject::destroyed, this, [this, tr, ancestor]() {
                        if (m_transformToAncestor.value(tr) == ancestor) m_transformToAncestor.remove(tr);
                    }));
                    const QMetaObject *mo = tr->metaObject();
                    for (int p = QObject::staticMetaObject.propertyCount(); p < mo->propertyCount(); ++p) {
                        const QMetaProperty prop = mo->property(p);
                        if (prop.hasNotifySignal()) {
                            watch.connections.push_back(
                                QObject::connect(tr, prop.notifySignal(), this, m_transformChangedSlot));
                        }
                    }
                }
            }
            it = m_ancestors.insert(ancestor, std::move(watch));
        }
        it.value().subscribers.insert(snap);
    }

    void eraseWatchedTransforms(const AncestorWatch &watch, QQuickItem *ancestor)
    {
        for (const QPointer<QObject> &tr : watch.watchedTransforms) {
            if (tr && m_transformToAncestor.value(tr.data()) == ancestor) {
                m_transformToAncestor.remove(tr.data());
            }
        }
    }

    void unwatchAncestor(QQuickItem *ancestor, PixelSnap *snap)
    {
        auto it = m_ancestors.find(ancestor);
        if (it == m_ancestors.end()) return;
        it.value().subscribers.remove(snap);
        if (!it.value().subscribers.isEmpty()) return;
        for (const QMetaObject::Connection &conn : it.value().connections) QObject::disconnect(conn);
        eraseWatchedTransforms(it.value(), ancestor);
        m_ancestors.erase(it);
    }

    void onAncestorDestroyed(QQuickItem *ancestor)
    {
        auto it = m_ancestors.find(ancestor);
        if (it == m_ancestors.end()) return;
        const QSet<PixelSnap *> subs = std::move(it.value().subscribers);
        for (const QMetaObject::Connection &conn : it.value().connections) QObject::disconnect(conn);
        eraseWatchedTransforms(it.value(), ancestor);
        m_ancestors.erase(it);
        for (PixelSnap *snap : subs) {
            snap->m_watchedAncestors.removeAll(ancestor);
            markRechain(snap);
        }
    }

    void detachChain(PixelSnap *snap)
    {
        for (QQuickItem *ancestor : snap->m_watchedAncestors) unwatchAncestor(ancestor, snap);
        snap->m_watchedAncestors.clear();
    }

    void rebuildChain(PixelSnap *snap)
    {
        detachChain(snap);
        if (!snap->m_item) return;
        for (QQuickItem *ancestor = snap->m_item->parentItem(); ancestor; ancestor = ancestor->parentItem()) {
            snap->m_watchedAncestors.push_back(ancestor);
            watchAncestor(ancestor, snap);
        }
    }

    void markSubscribersDirty(QQuickItem *ancestor)
    {
        const auto it = m_ancestors.constFind(ancestor);
        if (it == m_ancestors.cend()) return;
        for (PixelSnap *snap : it.value().subscribers) markDirty(snap);
    }

    void markSubscribersRechain(QQuickItem *ancestor)
    {
        const auto it = m_ancestors.constFind(ancestor);
        if (it == m_ancestors.cend()) return;
        const QSet<PixelSnap *> subs = it.value().subscribers;
        for (PixelSnap *snap : subs) markRechain(snap);
    }

    void flush()
    {
        if (m_rechainQueue.isEmpty() && m_dirtyQueue.isEmpty()) return;

        if (!m_rechainQueue.isEmpty()) {
            QVector<QPointer<PixelSnap>> pendingRechain;
            pendingRechain.swap(m_rechainQueue);
            for (const QPointer<PixelSnap> &snap : pendingRechain) {
                if (!snap || !m_allSnaps.contains(snap.data())) continue;
                snap->m_rechain = false;
                rebuildChain(snap.data());
            }
        }

        if (m_dirtyQueue.isEmpty()) return;
        QVector<QPointer<PixelSnap>> pendingDirty;
        pendingDirty.swap(m_dirtyQueue);
        QHash<QQuickItem *, CachedSceneTransform> transformCache;
        transformCache.reserve(pendingDirty.size() * 2);

        for (const QPointer<PixelSnap> &snap : pendingDirty) {
            if (!snap || !m_allSnaps.contains(snap.data())) continue;
            snap->m_dirty = false;
            QQuickItem *item = snap->m_item;
            if (!item || !item->isVisible()) continue;
            QQuickItem *parent = item->parentItem();
            if (!parent) {
                snap->applyParentTransform(QTransform(), false);
                continue;
            }
            const CachedSceneTransform toScene = sceneTransformOf(parent, transformCache);
            snap->applyParentTransform(toScene.transform, toScene.ok);
        }
    }

    QQuickWindow *m_window = nullptr;
    QMetaMethod m_transformChangedSlot;
    QSet<PixelSnap *> m_allSnaps;
    QHash<QQuickItem *, AncestorWatch> m_ancestors;
    QHash<QObject *, QQuickItem *> m_transformToAncestor;
    QVector<QPointer<PixelSnap>> m_dirtyQueue;
    QVector<QPointer<PixelSnap>> m_rechainQueue;
};

} // namespace span::application::detail

PixelSnap::PixelSnap(QObject *parent) : QQuickTransform(parent) {}

PixelSnap::~PixelSnap()
{
    disconnectItem();
    if (m_coordinator) m_coordinator->unregisterSnap(this);
}

void PixelSnap::disconnectItem()
{
    for (const QMetaObject::Connection &conn : m_itemConnections) QObject::disconnect(conn);
    m_itemConnections.clear();
}

void PixelSnap::setItem(QQuickItem *item)
{
    if (m_item == item) return;
    disconnectItem();
    if (m_coordinator) {
        m_coordinator->unregisterSnap(this);
        m_coordinator = nullptr;
    }
    m_window = nullptr;
    m_item = item;
    if (item) {
        m_itemConnections.push_back(connect(item, &QQuickItem::windowChanged, this, &PixelSnap::attachWindow));
        m_itemConnections.push_back(connect(item, &QQuickItem::xChanged, this, [this]() {
            if (m_coordinator) m_coordinator->markDirty(this);
        }));
        m_itemConnections.push_back(connect(item, &QQuickItem::yChanged, this, [this]() {
            if (m_coordinator) m_coordinator->markDirty(this);
        }));
        m_itemConnections.push_back(connect(item, &QQuickItem::parentChanged, this, [this]() {
            if (m_coordinator) m_coordinator->markRechain(this);
        }));
        m_itemConnections.push_back(connect(item, &QQuickItem::visibleChanged, this, [this]() {
            if (m_coordinator && m_item && m_item->isVisible()) m_coordinator->markDirty(this);
        }));
        m_itemConnections.push_back(connect(item, &QObject::destroyed, this, [this]() {
            if (m_coordinator) {
                m_coordinator->unregisterSnap(this);
                m_coordinator = nullptr;
            }
            m_window = nullptr;
            m_itemConnections.clear();
        }));
    }
    QQuickWindow *nextWindow = item ? item->window() : nullptr;
    if (nextWindow) {
        attachWindow(nextWindow);
    } else {
        realign();
    }
    emit itemChanged();
}

void PixelSnap::attachWindow(QQuickWindow *window)
{
    if (m_window == window) return;
    if (m_coordinator) {
        m_coordinator->unregisterSnap(this);
        m_coordinator = nullptr;
    }
    m_window = window;
    if (window) {
        m_coordinator = span::application::detail::PixelSnapCoordinator::forWindow(window);
        m_coordinator->registerSnap(this);
    }
    realign();
}

void PixelSnap::realign()
{
    QQuickItem *parent = m_item ? m_item->parentItem() : nullptr;
    if (m_window && parent) {
        if (!m_item->isVisible()) return;
        bool ok = false;
        const QTransform toScene = parent->itemTransform(nullptr, &ok);
        applyParentTransform(toScene, ok);
        return;
    }
    applyParentTransform(QTransform(), false);
}

void PixelSnap::applyParentTransform(const QTransform &toScene, bool ok)
{
    ++m_realignCount;
    QPointF next;
    // Disable under rotation where no axis-aligned pixel grid exists.
    if (m_window && m_item && ok && toScene.type() <= QTransform::TxScale && toScene.m11() > 0 && toScene.m22() > 0) {
        const qreal dpr = m_window->effectiveDevicePixelRatio();
        const QPointF origin = toScene.map(m_item->position());
        next = QPointF((snapped(origin.x(), dpr) - origin.x()) / toScene.m11(),
                       (snapped(origin.y(), dpr) - origin.y()) / toScene.m22());
    }
    if (std::abs(next.x() - m_offset.x()) < kEpsilon && std::abs(next.y() - m_offset.y()) < kEpsilon) return;
    m_offset = next;
    update();
}

void PixelSnap::applyTo(QMatrix4x4 *matrix) const
{
    if (!m_offset.isNull()) matrix->translate(float(m_offset.x()), float(m_offset.y()));
}

#include "pixel_snap.moc"
