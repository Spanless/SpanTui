#pragma once

#include "application/git_history_filter_model.h"

#include <QColor>
#include <QHash>
#include <QMetaObject>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QString>
#include <QVariantList>
#include <QVector>

// Not final: qml_types.h derives a QML registration wrapper from default-constructible foreign types.
class GitCommitGraphItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(GitHistoryFilterModel *model READ model WRITE setModel NOTIFY modelChanged FINAL)
    Q_PROPERTY(QString selectedHash READ selectedHash WRITE setSelectedHash NOTIFY selectedHashChanged FINAL)
    Q_PROPERTY(qreal scrollY READ scrollY WRITE setScrollY NOTIFY scrollYChanged FINAL)
    Q_PROPERTY(qreal rowHeight READ rowHeight WRITE setRowHeight NOTIFY layoutChanged FINAL)
    Q_PROPERTY(qreal devicePixelRatio READ devicePixelRatio WRITE setDevicePixelRatio NOTIFY layoutChanged FINAL)
    Q_PROPERTY(QVariantList palette READ palette WRITE setPalette NOTIFY appearanceChanged FINAL)
    Q_PROPERTY(qreal fadeSegment READ fadeSegment WRITE setFadeSegment NOTIFY appearanceChanged FINAL)
    Q_PROPERTY(qreal fadeNode READ fadeNode WRITE setFadeNode NOTIFY appearanceChanged FINAL)
    Q_PROPERTY(qreal graphMaxWidth READ graphMaxWidth WRITE setGraphMaxWidth NOTIFY layoutChanged FINAL)
    Q_PROPERTY(bool hoverActive READ hoverActive WRITE setHoverActive NOTIFY hoverChanged FINAL)
    Q_PROPERTY(QPointF hoverPosition READ hoverPosition WRITE setHoverPosition NOTIFY hoverChanged FINAL)
    Q_PROPERTY(int laneMax READ laneMax NOTIFY metricsChanged FINAL)
    Q_PROPERTY(qreal lanePitch READ lanePitch NOTIFY metricsChanged FINAL)
    Q_PROPERTY(qreal graphWidth READ graphWidth NOTIFY metricsChanged FINAL)
    Q_PROPERTY(QString hoveredHash READ hoveredHash NOTIFY hoveredHashChanged FINAL)

public:
    explicit GitCommitGraphItem(QQuickItem *parent = nullptr);
    ~GitCommitGraphItem() override;

    GitHistoryFilterModel *model() const { return m_model; }
    void setModel(GitHistoryFilterModel *model);

    QString selectedHash() const { return m_selectedHash; }
    void setSelectedHash(const QString &hash);

    qreal scrollY() const { return m_scrollY; }
    void setScrollY(qreal y);

    qreal rowHeight() const { return m_rowHeight; }
    void setRowHeight(qreal height);

    qreal devicePixelRatio() const { return m_devicePixelRatio; }
    void setDevicePixelRatio(qreal dpr);

    QVariantList palette() const { return m_paletteVariants; }
    void setPalette(const QVariantList &palette);

    qreal fadeSegment() const { return m_fadeSegment; }
    void setFadeSegment(qreal fade);

    qreal fadeNode() const { return m_fadeNode; }
    void setFadeNode(qreal fade);

    qreal graphMaxWidth() const { return m_graphMaxWidth; }
    void setGraphMaxWidth(qreal maxWidth);

    bool hoverActive() const { return m_hoverActive; }
    void setHoverActive(bool active);

    QPointF hoverPosition() const { return m_hoverPosition; }
    void setHoverPosition(const QPointF &position);

    int laneMax() const { return m_laneMax; }
    qreal lanePitch() const { return m_lanePitch; }
    qreal graphWidth() const { return m_graphWidth; }
    QString hoveredHash() const { return m_hoveredHash; }

    bool pathActive() const { return m_pathActive; }
    bool isIndexDirty() const { return m_indexDirty; }
    int hotRow() const { return m_hotRow; }
    bool isRowOnPath(const QString &hash) const { return m_pathRows.contains(hash); }

    Q_INVOKABLE qreal laneX(int lane) const;

signals:
    void modelChanged();
    void selectedHashChanged();
    void scrollYChanged();
    void layoutChanged();
    void appearanceChanged();
    void hoverChanged();
    void metricsChanged();
    void hoveredHashChanged();

protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    void disconnectProxy();
    void disconnectSource();
    void attachSourceHistory();
    void handleFilteringChanged();
    void indexSourceRows(int first, int last);
    void updateSourceRows(int first, int last);
    void rebuildIndex();
    bool recomputeMetrics();
    void updateHoverState();
    void rebuildPath();
    void markGeometryDirty();
    int graphLanes() const;
    QColor colorForSlot(int slot) const;
    bool segmentOnPath(const QString &kind, const QString &target, int row, const QString &itemHash,
                       const QString &firstParent) const;

    QPointer<GitHistoryFilterModel> m_model;
    QPointer<GitItemModel> m_sourceHistory;
    QVector<QMetaObject::Connection> m_proxyConnections;
    QVector<QMetaObject::Connection> m_sourceConnections;

    QString m_selectedHash;
    QString m_hoveredHash;
    int m_hotRow = -1;
    qreal m_scrollY = 0.0;
    qreal m_rowHeight = 30.0;
    qreal m_devicePixelRatio = 1.0;
    qreal m_fadeSegment = 0.55;
    qreal m_fadeNode = 0.85;
    qreal m_graphMaxWidth = 200.0;
    bool m_hoverActive = false;
    QPointF m_hoverPosition;

    QVariantList m_paletteVariants;
    QVector<QColor> m_palette;

    QHash<QString, int> m_rowOfHash;
    QHash<QString, QString> m_firstParentOf;
    QVector<QString> m_hashByRow;
    QVector<int> m_laneCountByRow;
    QHash<QString, int> m_pathRows;
    bool m_pathActive = false;
    bool m_indexDirty = true;
    bool m_geometryDirty = true;

    int m_laneMax = 1;
    qreal m_lanePitch = 14.0;
    qreal m_graphWidth = 24.0;
};
