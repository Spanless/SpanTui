#pragma once

namespace span::remote {

inline constexpr int kRemoteExistsExitCode = 17;
inline constexpr int kListEnterFailedExitCode = 2;
inline constexpr int kListMissingFindExitCode = 3;
inline constexpr int kListReadFailedExitCode = 4;

inline constexpr char kAskpassPipeEnv[] = "SPANTUI_ASKPASS_PIPE";
inline constexpr char kAskpassTokenEnv[] = "SPANTUI_ASKPASS_TOKEN";

} // namespace span::remote
