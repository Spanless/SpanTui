#pragma once

#include <QMetaObject>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>

class QQuickWindow;

class PixelSnap : public QQuickTransform {
    Q_OBJECT
    Q_PROPERTY(QQuickItem *item READ item WRITE setItem NOTIFY itemChanged FINAL)

public:
    explicit PixelSnap(QObject *parent = nullptr);

    QQuickItem *item() const { return m_item; }
    void setItem(QQuickItem *item);
    QPointF offset() const { return m_offset; }

    void applyTo(QMatrix4x4 *matrix) const override;

    void realign();

signals:
    void itemChanged();

private:
    void attachWindow(QQuickWindow *window);

    QPointer<QQuickItem> m_item;
    QPointer<QQuickWindow> m_window;
    QMetaObject::Connection m_windowConnection;
    QMetaObject::Connection m_frameConnection;
    QPointF m_offset;
};
