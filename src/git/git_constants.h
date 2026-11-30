#pragma once

#include <QLatin1StringView>

inline constexpr int kGitDiffMaxLines = 5000;
inline constexpr int kGitDiffMaxColumns = 1000;

inline constexpr int kGitHistoryPageSize = 500;

inline constexpr QLatin1StringView kGitOperationRefresh{"refresh"};
inline constexpr QLatin1StringView kGitOperationDiscover{"discover"};
inline constexpr QLatin1StringView kGitOperationHistory{"history"};
inline constexpr QLatin1StringView kGitOperationHistoryParse{"history-parse"};
inline constexpr QLatin1StringView kGitOperationBranches{"branches"};
inline constexpr QLatin1StringView kGitOperationWorktrees{"worktrees"};
inline constexpr QLatin1StringView kGitOperationCommitDetails{"commit-details"};
inline constexpr QLatin1StringView kGitOperationCommitFiles{"commit-files"};
inline constexpr QLatin1StringView kGitOperationCommitFilesStats{"commit-files-stats"};
inline constexpr QLatin1StringView kGitOperationWorktreeStatus{"worktree-status"};

inline constexpr int kGitWorktreeProbeLimit = 16;
