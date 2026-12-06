#pragma once

#include "terminal/api/terminal_types.h"

#include <QFont>

#include <array>

namespace span::terminal {

class TerminalFontSet final {
public:
    static constexpr int kStyleVariantCount = 4;

    TerminalFontSet();

    static constexpr int styleVariantIndex(bool bold, bool italic) noexcept
    {
        return (bold ? 1 : 0) | (italic ? 2 : 0);
    }
    static constexpr int styleVariantIndex(const CellStyle &style) noexcept
    {
        return styleVariantIndex(style.bold(), style.italic());
    }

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
    const QFont &styleFont(int variantIndex) const;
    const QFont &styleFont(bool bold, bool italic) const { return styleFont(styleVariantIndex(bold, italic)); }
    QFont fontForStyle(const CellStyle &style) const;
    qreal cellWidth() const;
    qreal cellHeight() const;
    qreal baseline() const;
    qreal devicePixelRatio() const;
    bool boldFaceAvailable() const;

private:
    void rebuildStyleFonts();
    void updateMetrics();

    QFont m_requestedFont;
    QFont m_font;
    std::array<QFont, kStyleVariantCount> m_styleFonts;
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
    QString m_italicStyleName;
    QFont::Weight m_italicWeight = QFont::Normal;
    QString m_boldItalicStyleName;
    QFont::Weight m_boldItalicWeight = QFont::Bold;
};

} // namespace span::terminal
