#pragma once

#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QtGlobal>

namespace span::terminal {

class TerminalGlyphGeometry final {
public:
    static qreal devicePixelRatio(qreal ratio);
    static qreal snap(qreal value, qreal devicePixelRatio);
    static qreal lightStroke(qreal devicePixelRatio);
    static qreal heavyStroke(qreal devicePixelRatio);
    static qreal brailleDot(qreal devicePixelRatio);
};

struct TerminalCoverageMeshVertex {
    QPointF position;
    quint8 coverage = 0;
};

struct TerminalCoverageMesh {
    QVector<TerminalCoverageMeshVertex> vertices;
    QVector<quint16> indices;
    qreal fringeWidth = 0.0;

    bool isEmpty() const { return vertices.isEmpty() || indices.isEmpty(); }
};

class TerminalStrokeMeshBuilder final {
public:
    static TerminalCoverageMesh build(const QVector<QPointF> &centerLine, const QVector<QPointF> &normals,
                                      qreal strokeWidth, qreal devicePixelRatio);
};

struct TerminalStrokePath {
    QVector<QPointF> centerLine;
    QVector<QPointF> normals;
    qreal width = 0.0;
};

struct TerminalBoxDrawingGeometry {
    QVector<TerminalStrokePath> strokes;

    bool isEmpty() const { return strokes.isEmpty(); }
};

class TerminalBoxDrawing final {
public:
    static bool supports(char32_t codepoint);
    static bool supports(const QString &text);
    static TerminalBoxDrawingGeometry geometry(const QString &text, const QRectF &cell, qreal devicePixelRatio);
};

class TerminalBlockElements final {
public:
    static bool supports(char32_t codepoint);
    static bool supports(const QString &text);
    static QVector<QRectF> rectangles(const QString &text, const QRectF &cell, qreal devicePixelRatio);
};

struct TerminalBrailleGeometry {
    QVector<QPointF> dotCenters;
    qreal coreDiameter = 0.0;
    qreal fringeWidth = 0.0;
    qreal horizontalPitch = 0.0;
    qreal verticalPitch = 0.0;

    bool isEmpty() const { return dotCenters.isEmpty() || coreDiameter <= 0.0; }
};

class TerminalBraille final {
public:
    static bool supports(char32_t codepoint);
    static bool supports(const QString &text);
    static TerminalBrailleGeometry geometry(const QString &text, const QRectF &cell, qreal devicePixelRatio);
};

class TerminalBrailleMeshBuilder final {
public:
    static TerminalCoverageMesh build(const TerminalBrailleGeometry &geometry);
};

} // namespace span::terminal
