#pragma once

#include <QStringView>
#include <QTextLine>
#include <QVarLengthArray>

#include <utility>

namespace span::graphics::unicode {

int codepointWidth(char32_t cp) noexcept;
int displayColumns(QStringView text, int tabWidth) noexcept;
bool containsRtl(QStringView text) noexcept;
QVarLengthArray<std::pair<qreal, qreal>, 4> visualSelectionSpans(const QTextLine &line, QStringView text, int startCol,
                                                                 int endCol);
int previousGraphemeOffset(QStringView text, int index);
int nextGraphemeOffset(QStringView text, int index);
int clampSurrogateBoundary(QStringView text, int index) noexcept;

} // namespace span::graphics::unicode
