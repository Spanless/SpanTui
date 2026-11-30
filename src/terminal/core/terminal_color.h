#pragma once

#include "terminal/terminal_constants.h"

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace span::terminal {

qreal relativeLuminance(const QColor &color);
qreal contrastRatio(const QColor &first, const QColor &second);
bool isLightSurface(const QColor &background);

QString colorFgBg(const QColor &foreground, const QColor &background);

QColor ensureMinimumContrast(const QColor &foreground,
                             const QColor &background,
                             qreal minimumRatio = kMinimumReadableContrast);

// Must stay aligned with Theme.qml terminal defaults.
QColor defaultSurfaceForeground(bool dark);
QColor defaultSurfaceBackground(bool dark);
QVector<QColor> defaultAnsiPalette(bool dark);

struct TerminalColorScheme {
    QString name;
    QColor foreground;
    QColor background;
    QColor cursorColor;
    QColor selectionBackground;
    QVector<QColor> ansi;
    QColor uiBackground;
    QColor uiPlate;
    QColor uiAccent;
    QColor uiHover;
    QColor uiSelection;
    QColor uiPressed;

    bool isValid() const;
};

void completeSchemeUi(TerminalColorScheme *scheme);

QVector<TerminalColorScheme> builtinColorSchemes();

QJsonObject schemeToJson(const TerminalColorScheme &scheme);
bool schemeFromJson(const QString &name,
                    const QJsonObject &object,
                    TerminalColorScheme *out);

} // namespace span::terminal
