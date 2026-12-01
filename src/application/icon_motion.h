#pragma once

#include <QAbstractAnimation>
#include <QHash>
#include <QList>
#include <QMatrix4x4>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QQmlParserStatus>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <array>

class QJsonObject;
class QTimer;
class UiIconCatalog;

struct IconMotionSpec {
    enum class Property { Rotate, TranslateX, TranslateY, Scale, ScaleX, ScaleY, Opacity, Draw, Morph, Tint, Fill };
    enum class Easing { Linear, In, Out, InOut, Back };
    enum Layer { Hover, Press, Active, LayerCount };

    struct Key {
        double t = 0;
        double value = 0;
        Easing easing = Easing::InOut;
    };
    struct Track {
        int part = 0;
        Property property = Property::Rotate;
        QList<Key> keys;
        double duration = 1;
        double delay = 0;
        bool loop = false;
    };
    struct Part {
        QString id;
        QString path;
        int parent = -1;
        QPointF origin;
        bool solid = false;
        QString tint;
        double restOpacity = 1;
        double restFill = 1;
        double wrap = 0;
        double length = 0;
        QStringList morphSeparators;
        QList<double> morphFrom;
        QList<double> morphTo;

        bool morphs() const { return !morphFrom.isEmpty(); }
        QString morphPath(double t) const;
    };

    QList<Part> parts;
    std::array<QList<Track>, LayerCount> layers;

    static bool parse(const QJsonObject &json, const QHash<QString, QString> &paths,
                      IconMotionSpec *out, QString *error);
    double layerLength(Layer layer) const;
};

struct IconMotionFrame {
    QMatrix4x4 matrix;
    double opacity = 1;
    double draw = 1;
    double tint = 0;
    double fill = 1;
    double morph = 0;
};

class IconMotionPlayer {
public:
    explicit IconMotionPlayer(const IconMotionSpec *spec = nullptr);

    void setReducedMotion(bool reduced);
    void setHovered(bool hovered, double now);
    void setActive(bool active, double now, bool instant = false);
    void press(double now);

    QList<IconMotionFrame> evaluate(double now);
    bool settled(double now) const;
    bool atRest(double now) const;

private:
    struct LayerState {
        bool running = false;
        double start = 0;
        QHash<int, double> from;
        double fromAt = 0;
        QHash<int, double> residual;
        double residualAt = 0;
    };

    QHash<int, double> sample(int layer, double now);
    QHash<int, double> normalized(const QHash<int, double> &values) const;
    double wrapOf(int key) const;
    double activeWeight(double now) const;
    double settleMs() const;
    bool layerSettled(int layer, double now) const;
    void turnOn(int layer, double now);
    void turnOff(int layer, double now);

    const IconMotionSpec *m_spec = nullptr;
    std::array<LayerState, IconMotionSpec::LayerCount> m_layers;
    QSet<int> m_activeKeys;
    bool m_reduced = false;
};

class IconMotion : public QObject, public QQmlParserStatus {
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    Q_MOC_INCLUDE("application/ui_icon_catalog.h")
    Q_PROPERTY(UiIconCatalog *catalog READ catalog WRITE setCatalog NOTIFY catalogChanged FINAL)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY nameChanged FINAL)
    Q_PROPERTY(bool hovered READ hovered WRITE setHovered NOTIFY hoveredChanged FINAL)
    Q_PROPERTY(bool hoverIntent READ hoverIntent WRITE setHoverIntent NOTIFY hoverIntentChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(bool reduceMotion READ reduceMotion WRITE setReduceMotion NOTIFY reduceMotionChanged FINAL)
    Q_PROPERTY(bool engaged READ engaged NOTIFY engagedChanged FINAL)
    Q_PROPERTY(QVariantList parts READ parts NOTIFY partsChanged FINAL)
    Q_PROPERTY(QVariantList frame READ frame NOTIFY frameChanged FINAL)

public:
    explicit IconMotion(QObject *parent = nullptr);
    ~IconMotion() override;

    UiIconCatalog *catalog() const;
    void setCatalog(UiIconCatalog *catalog);
    QString name() const;
    void setName(const QString &name);
    bool hovered() const;
    void setHovered(bool hovered);
    bool hoverIntent() const;
    void setHoverIntent(bool intent);
    bool active() const;
    void setActive(bool active);
    bool reduceMotion() const;
    void setReduceMotion(bool reduce);

    bool engaged() const;
    QVariantList parts() const;
    QVariantList frame() const;

    Q_INVOKABLE void press();

    void classBegin() override;
    void componentComplete() override;

signals:
    void catalogChanged();
    void nameChanged();
    void hoveredChanged();
    void hoverIntentChanged();
    void activeChanged();
    void reduceMotionChanged();
    void engagedChanged();
    void partsChanged();
    void frameChanged();

private:
    class Clock;
    friend class Clock;

    void reload();
    void tick(double now);
    void refresh();
    void applyHover();

    QPointer<UiIconCatalog> m_catalog;
    bool m_complete = true;
    bool m_refreshing = false;
    QString m_name;
    bool m_hovered = false;
    bool m_hoverIntent = true;
    bool m_hoverApplied = false;
    QTimer *m_hoverDelay = nullptr;
    bool m_active = false;
    bool m_reduce = false;
    bool m_engaged = false;
    const IconMotionSpec *m_spec = nullptr;
    IconMotionPlayer m_player;
    QVariantList m_parts;
    QVariantList m_frame;
    Clock *m_clock = nullptr;
    double m_time = 0;
    double m_clockBase = 0;
};
