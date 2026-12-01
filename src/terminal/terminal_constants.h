#pragma once

#include <QLatin1StringView>
#include <QtGlobal>

namespace span::terminal {

inline constexpr QLatin1StringView kSessionCommandLineKey{"commandLine"};
inline constexpr QLatin1StringView kSessionEnvironmentKey{"environment"};
inline constexpr QLatin1StringView kSessionColumnsKey{"columns"};
inline constexpr QLatin1StringView kSessionRowsKey{"rows"};
inline constexpr QLatin1StringView kSessionMaxScrollbackKey{"maxScrollback"};

inline constexpr int kDefaultColumns = 120;
inline constexpr int kDefaultRows = 32;

inline constexpr QLatin1StringView kCursorStyleBlock{"block"};
inline constexpr QLatin1StringView kCursorStyleBar{"bar"};
inline constexpr QLatin1StringView kCursorStyleUnderline{"underline"};

inline constexpr QLatin1StringView kActionCopy{"terminal.copy"};
inline constexpr QLatin1StringView kActionPaste{"terminal.paste"};
inline constexpr QLatin1StringView kActionPreviousPrompt{"terminal.previousPrompt"};
inline constexpr QLatin1StringView kActionNextPrompt{"terminal.nextPrompt"};

inline constexpr int kDefaultFrameRate = 60;
inline constexpr int kMinimumFrameRate = 30;
inline constexpr int kMaximumFrameRate = 360;

inline constexpr QLatin1StringView kDefaultDarkColorScheme{"Span Dark"};
inline constexpr QLatin1StringView kDefaultLightColorScheme{"Span Light"};

inline constexpr int kDefaultMaxScrollbackLines = 100'000;

// WCAG AA contrast floor for font-shaped text; box/block/braille chrome excluded.
inline constexpr qreal kMinimumReadableContrast = 4.5;

inline constexpr qsizetype kOutputQueueMaximumBytes = 1024 * 1024;

inline constexpr qint64 kMidWriteHoldMs = 50;
inline constexpr qint64 kSynchronizedStallMs = 250;
inline constexpr qint64 kImplicitRedrawQuietMs = 50;
inline constexpr qint64 kImplicitRedrawMaxHoldMs = 1000;
inline constexpr qint64 kRepaintSettleWindowMs = 750;
inline constexpr qint64 kRepaintQuietMs = 50;
inline constexpr qint64 kRepaintMaxHoldMs = 350;

inline constexpr qint64 kCursorBlinkCycleMs = 1060;
inline constexpr int kCursorSmoothTickMs = 33;
inline constexpr int kCursorDiscreteTickMs = 530;
inline constexpr qint64 kCursorBlinkHoldMs = 5000;
inline constexpr qreal kCursorMinimumOpacity = 0.0;

inline constexpr double kScrollTimeConstantMs = 40.0;
inline constexpr double kScrollSettleLines = 0.01;
inline constexpr qint64 kScrollMaxFrameMs = 33;

inline constexpr QLatin1StringView kPasteStagingDirectoryName{"paste-images"};
inline constexpr qsizetype kPasteImageMaxBytes = 10 * 1024 * 1024;
inline constexpr qint64 kPasteStagingMaxAgeSeconds = 24 * 60 * 60;
inline constexpr int kPasteStagingMaxFiles = 50;
inline constexpr QLatin1StringView kPasteMimeText{"text/plain"};
inline constexpr QLatin1StringView kPasteMimePng{"image/png"};

} // namespace span::terminal
