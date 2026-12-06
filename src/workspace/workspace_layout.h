#pragma once

#include "workspace/layout_tree.h"
#include "workspace/workspace_constants.h"
#include "workspace/workspace_layout_json.h"

#include <QAbstractListModel>
#include <QHash>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <limits>
#include <optional>

namespace span {
namespace workspace {

class WorkspaceLayout final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int leftWidth READ leftWidth NOTIFY geometryChanged FINAL)
    Q_PROPERTY(bool leftCollapsed READ leftCollapsed NOTIFY geometryChanged FINAL)
    Q_PROPERTY(int rightWidth READ rightWidth NOTIFY geometryChanged FINAL)
    Q_PROPERTY(bool rightCollapsed READ rightCollapsed NOTIFY geometryChanged FINAL)
    Q_PROPERTY(int leftPanelWidth READ leftPanelWidth NOTIFY geometryChanged FINAL)
    Q_PROPERTY(int rightPanelWidth READ rightPanelWidth NOTIFY geometryChanged FINAL)
    Q_PROPERTY(bool leftFloating READ leftFloating NOTIFY sidesChanged FINAL)
    Q_PROPERTY(bool rightFloating READ rightFloating NOTIFY sidesChanged FINAL)
    Q_PROPERTY(bool leftOverlayOpen READ leftOverlayOpen NOTIFY sidesChanged FINAL)
    Q_PROPERTY(bool rightOverlayOpen READ rightOverlayOpen NOTIFY sidesChanged FINAL)
    Q_PROPERTY(bool leftShown READ leftShown NOTIFY sidesChanged FINAL)
    Q_PROPERTY(bool rightShown READ rightShown NOTIFY sidesChanged FINAL)
    Q_PROPERTY(QString rightPage READ rightPage NOTIFY rightPageChanged FINAL)
    Q_PROPERTY(QVariantList centerSeams READ centerSeams NOTIFY centerSeamsChanged FINAL)
    Q_PROPERTY(QString focusedTileId READ focusedTileId NOTIFY focusedTileIdChanged FINAL)
    Q_PROPERTY(int tilesRevision READ tilesRevision NOTIFY tilesChanged FINAL)

public:
    enum Role { IdRole = Qt::UserRole + 1, KindRole, ZoneRole, CellRole, EdgesRole, SessionIdRole, ProjectPathRole };
    enum DropSlot {
        DropUpper = layout_tree::DropUpper,
        DropLower = layout_tree::DropLower,
        DropLeft = layout_tree::DropLeft,
        DropRight = layout_tree::DropRight,
        DropSwap = layout_tree::DropSwap
    };
    Q_ENUM(DropSlot)
    enum TileEdge {
        EdgeTop = layout_tree::EdgeTop,
        EdgeLeft = layout_tree::EdgeLeft,
        EdgeRight = layout_tree::EdgeRight,
        EdgeBottom = layout_tree::EdgeBottom
    };
    Q_ENUM(TileEdge)

    using Tile = span::workspace::Tile;

    explicit WorkspaceLayout(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int leftWidth() const;
    bool leftCollapsed() const { return m_leftCollapsed; }
    int rightWidth() const;
    bool rightCollapsed() const { return m_rightCollapsed; }
    int leftPanelWidth() const { return m_leftWidthStored; }
    int rightPanelWidth() const { return m_rightWidthStored; }
    bool leftFloating() const { return m_leftFloating; }
    bool rightFloating() const { return m_rightFloating; }
    bool leftOverlayOpen() const { return m_leftOverlayOpen; }
    bool rightOverlayOpen() const { return m_rightOverlayOpen; }
    bool leftShown() const;
    bool rightShown() const;
    QString rightPage() const { return m_rightPage; }
    QVariantList centerSeams() const { return m_seams; }
    const LayoutNode &centerTree() const { return m_center; }
    QRectF centerArea() const;
    QRectF tileCell(const QString &id) const { return m_cells.value(id); }
    QString focusedTileId() const { return m_focusedTileId; }
    int tilesRevision() const { return m_tilesRevision; }

    QString showProjectsTile();
    QString addProjectTile(const QString &kind, const QString &projectPath);
    Q_INVOKABLE bool applyCenterDrop(const QString &id, const QString &targetTileId, int slot);
    Q_INVOKABLE QVariantMap resolveCenterDrop(const QString &id, qreal x, qreal y, const QString &prevTargetTileId = {},
                                              int prevSlot = -1,
                                              qreal originX = std::numeric_limits<qreal>::quiet_NaN(),
                                              qreal originY = std::numeric_limits<qreal>::quiet_NaN(),
                                              bool guardOriginBand = false) const;
    bool closeTile(const QString &id);
    Q_INVOKABLE bool setLeftWidth(int px, int windowInnerWidth);
    Q_INVOKABLE bool setRightWidth(int px, int windowInnerWidth);
    Q_INVOKABLE bool setSideCollapsed(const QString &zone, bool collapsed);
    Q_INVOKABLE bool setSideShown(const QString &zone, bool shown);
    Q_INVOKABLE bool sideShown(const QString &zone) const;
    Q_INVOKABLE void closeOverlays();
    Q_INVOKABLE int clampedSideWidth(const QString &zone, int px, int windowInnerWidth) const;
    Q_INVOKABLE bool setRightPage(const QString &page);
    Q_INVOKABLE bool setCenterSeam(const QString &path, int index, qreal position);
    void beginViewportTransaction();
    bool previewViewport(int width, int height);
    void commitViewport();
    QString toJson() const;
    bool restoreFromJson(const QString &json);
    void focusTile(const QString &id);
    bool setTileSessionId(const QString &id, const QString &sessionId);
    QString tileIdForSession(const QString &sessionId) const;
    QString tileIdForKindAndProject(const QString &kind, const QString &projectPath) const;
    int tileCountForProject(const QString &projectPath) const;
    bool reconcileReferences(const QStringList &scopes, const QHash<QString, QString> &sessionScopes);

    const QVector<Tile> &tiles() const { return m_tiles; }
    std::optional<Tile> tile(const QString &id) const;
    Q_INVOKABLE QVariantMap tileById(const QString &id) const;
signals:
    void tilesChanged();
    void geometryChanged();
    void rightPageChanged();
    void layoutCommitted();
    void focusedTileIdChanged();
    void sidesChanged();
    void centerSeamsChanged();

private:
    static bool isLegalRightPage(const QString &page);
    static QVariantMap tileToMap(const Tile &tile);

    int indexOfId(const QString &id) const;
    bool hasProjectsTile() const;
    QString allocateId();
    void rememberId(const QString &id);
    QString insertNewTile(const Tile &tile);
    bool setSideWidth(int px, int windowInnerWidth, int &stored, bool &collapsed,
                      int minWidth, int otherWidth);
    struct CenterDelta {
        QStringList cells;
        bool seams = false;
    };
    CenterDelta relayoutCenter();
    void announceCenter(const CenterDelta &delta, const QString &skipId = {});
    bool refreshCenter();
    layout_tree::MinSizes centerMinSizes() const;
    int centerMinWidthFor(const LayoutNode &tree, const layout_tree::MinSizes &mins) const;
    QRectF centerAreaFor(const LayoutNode &tree, const layout_tree::MinSizes &mins) const;
    bool updateFloating(int centerMin);
    struct SidePlan {
        bool leftFloats = false;
        bool rightFloats = false;
        int left = 0;
        int right = 0;
    };
    SidePlan planSides(int centerMin) const;
    SidePlan sideWidths(int centerMin, bool leftFloats, bool rightFloats) const;
    int centerMinWidth() const;
    int sideMaxWidth(int otherWidth) const;
    int sideState() const;
    void syncSides();
    void commitOrDeferGeometry();
    LayoutGeometry currentGeometry() const;
    void captureCommittedGeometry();
    void notifyTilesChanged();
    int centerPixelWidth() const;
    void resetToDefault();
    void setFocused(const QString &id);

    QVector<Tile> m_tiles;
    LayoutNode m_center;
    QHash<QString, QRectF> m_cells;
    QRectF m_cellArea;
    QVariantList m_seams;
    int m_leftWidthStored = kMinLeftWidth;
    bool m_leftCollapsed = false;
    int m_rightWidthStored = kDefaultRightWidth;
    bool m_rightCollapsed = true;
    QString m_rightPage = QStringLiteral("files");
    bool m_leftFloating = false;
    bool m_rightFloating = false;
    bool m_leftOverlayOpen = false;
    bool m_rightOverlayOpen = false;
    int m_announcedSides = 0;
    int m_windowInnerWidth = kDefaultWindowWidth;
    int m_centerHeight = kDefaultCenterHeight;
    int m_centerMinWidth = kMinCenterWidth;
    bool m_viewportCommitPending = false;
    bool m_viewportTransactionActive = false;
    LayoutGeometry m_committed;
    int m_nextId = 1;
    QString m_focusedTileId;
    int m_tilesRevision = 0;
};

}
}
