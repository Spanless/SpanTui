#pragma once

#include "terminal/api/terminal_types.h"

#include <QFont>

namespace span::terminal {

class TerminalFontSet final {
public:
    static QStringList availableFamilies(bool fixedPitchOnly);
    static QFont safeFixedFont(int pixelSize = 0);
    // Unshared QFont copy: QFont caches font engines without locking, so fonts
    // used on worker threads must not share private data with the GUI thread.
    static QFont isolatedCopy(const QFont &font);
    static QString drawableText(const QString &text);

    void setFont(const QFont &font);
    void setDevicePixelRatio(qreal ratio);
    void isolate();

    QFont baseFont() const;
    QFont fontForStyle(const CellStyle &style) const;
    qreal cellWidth() const;
    qreal cellHeight() const;
    qreal baseline() const;
    qreal devicePixelRatio() const;
    bool boldFaceAvailable() const;

private:
    void updateMetrics();

    QFont m_requestedFont;
    QFont m_font;
    qreal m_devicePixelRatio = 1.0;
    qreal m_cellWidth = 8.0;
    qreal m_cellHeight = 18.0;
    qreal m_baseline = 14.0;
    QString m_effectivePrimary;
    bool m_primaryAvailable = false;
    bool m_fallbackActive = false;
    bool m_boldFaceAvailable = false;
    QString m_boldStyleName;
    QFont::Weight m_boldWeight = QFont::Bold;
};

} // namespace span::terminal
