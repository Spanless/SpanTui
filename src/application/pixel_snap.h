#pragma once

#include <QMetaObject>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QVector>

class QQuickWindow;
class QTransform;

namespace span::application::detail {
class PixelSnapCoordinator;
}

class PixelSnap : public QQuickTransform {
    Q_OBJECT
    Q_PROPERTY(QQuickItem *item READ item WRITE setItem NOTIFY itemChanged FINAL)

public:
    explicit PixelSnap(QObject *parent = nullptr);
    ~PixelSnap() override;

    QQuickItem *item() const { return m_item; }
    void setItem(QQuickItem *item);
    QPointF offset() const { return m_offset; }
    quint64 realignCountForTesting() const { return m_realignCount; }

    void applyTo(QMatrix4x4 *matrix) const override;

    void realign();

signals:
    void itemChanged();

private:
    friend class span::application::detail::PixelSnapCoordinator;

    void disconnectItem();
    void attachWindow(QQuickWindow *window);
    void applyParentTransform(const QTransform &toScene, bool ok);

    QPointer<QQuickItem> m_item;
    QPointer<QQuickWindow> m_window;
    QPointer<span::application::detail::PixelSnapCoordinator> m_coordinator;
    QVector<QMetaObject::Connection> m_itemConnections;
    QVector<QQuickItem *> m_watchedAncestors;
    QPointF m_offset;
    quint64 m_realignCount = 0;
    bool m_dirty = false;
    bool m_rechain = false;
};
