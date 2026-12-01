#pragma once

#include <QLatin1StringView>

namespace span::core {

inline constexpr QLatin1StringView kProductName{"SpanTui"};

inline constexpr QLatin1StringView kSqliteDriver{"QSQLITE"};
inline constexpr QLatin1StringView kSqliteBusyTimeoutPragma{"pragma busy_timeout=3000"};
inline constexpr int kWorkspaceDatabaseVersion = 11;

inline constexpr int kProcessKillWaitMs = 1000;

}
