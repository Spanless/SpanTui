#include "platform/gui_thread_stack.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace span::platform {
namespace {

constexpr size_t kMaxStackFrames = 48;
constexpr size_t kFormatLineCapacity = 512;
constexpr DWORD kModulePathCapacity = 1024;

bool appendLine(char *buffer, size_t capacity, size_t &used, const char *line, size_t length) noexcept
{
    if (length == 0 || used + length >= capacity) {
        return false;
    }
    std::memcpy(buffer + used, line, length);
    used += length;
    buffer[used] = '\0';
    return true;
}

} // namespace

struct GuiThreadStackTarget {
    DWORD threadId = 0;
    HANDLE handle = nullptr;

    ~GuiThreadStackTarget()
    {
        if (handle) {
            CloseHandle(handle);
        }
    }
};

std::shared_ptr<GuiThreadStackTarget> captureCurrentThreadStackTarget()
{
    auto target = std::make_shared<GuiThreadStackTarget>();
    target->threadId = GetCurrentThreadId();
    const HANDLE process = GetCurrentProcess();
    HANDLE duplicated = nullptr;
    if (DuplicateHandle(process, GetCurrentThread(), process, &duplicated,
                        THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)
        != 0) {
        target->handle = duplicated;
    }
    return target;
}

size_t sampleThreadStack(const GuiThreadStackTarget *target, char *buffer, size_t capacity) noexcept
{
    if (!buffer || capacity == 0) {
        return 0;
    }
    buffer[0] = '\0';
    if (!target || !target->handle || capacity <= 1 || GetCurrentThreadId() == target->threadId) {
        return 0;
    }

    if (SuspendThread(target->handle) == static_cast<DWORD>(-1)) {
        return 0;
    }

    DWORD64 pcs[kMaxStackFrames] = {};
    size_t frameCount = 0;

    alignas(16) CONTEXT ctx{};
    ctx.ContextFlags = CONTEXT_FULL;
    if (GetThreadContext(target->handle, &ctx) != 0) {
#if defined(_M_AMD64) || defined(__x86_64__)
        for (size_t i = 0; i < kMaxStackFrames && ctx.Rip != 0; ++i) {
            pcs[frameCount++] = ctx.Rip;

            DWORD64 imageBase = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
            if (fn) {
                PVOID handlerData = nullptr;
                DWORD64 establisherFrame = 0;
                const DWORD64 prevRsp = ctx.Rsp;
                const DWORD64 prevRip = ctx.Rip;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData, &establisherFrame,
                                 nullptr);
                if (ctx.Rip == 0 || ctx.Rsp < prevRsp || (ctx.Rsp == prevRsp && ctx.Rip == prevRip)) {
                    break;
                }
            } else if (i == 0 && ctx.Rsp >= 0x10000ULL && (ctx.Rsp & 0x7u) == 0) {
                // Leaf function without a .pdata entry: return address sits at [Rsp].
                DWORD64 returnAddr = 0;
                std::memcpy(&returnAddr, reinterpret_cast<const void *>(static_cast<uintptr_t>(ctx.Rsp)),
                            sizeof(returnAddr));
                ctx.Rip = returnAddr;
                ctx.Rsp += sizeof(DWORD64);
            } else {
                break;
            }
        }
#endif
    }

    // Resume the target thread immediately before any module lookup or formatting.
    ResumeThread(target->handle);

    if (frameCount == 0) {
        return 0;
    }

    size_t used = 0;
    static constexpr char kHeader[] = "Stack (RtlVirtualUnwind):\r\n";
    if (!appendLine(buffer, capacity, used, kHeader, sizeof(kHeader) - 1)) {
        return 0;
    }

    char line[kFormatLineCapacity] = {};
    const DWORD moduleFlags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    for (size_t i = 0; i < frameCount; ++i) {
        HMODULE module = nullptr;
        int written = 0;
        if (GetModuleHandleExW(moduleFlags, reinterpret_cast<LPCWSTR>(static_cast<uintptr_t>(pcs[i])), &module) != 0
            && module != nullptr) {
            wchar_t modulePathW[kModulePathCapacity] = {};
            const DWORD pathLen = GetModuleFileNameW(module, modulePathW, kModulePathCapacity - 1);
            const wchar_t *baseW = L"?";
            if (pathLen > 0 && pathLen < kModulePathCapacity) {
                modulePathW[pathLen] = L'\0';
                baseW = modulePathW;
                for (const wchar_t *p = modulePathW; *p != L'\0'; ++p) {
                    if (*p == L'\\' || *p == L'/') {
                        baseW = p + 1;
                    }
                }
            }
            char baseUtf8[MAX_PATH * 3] = {};
            const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, baseW, -1, baseUtf8, static_cast<int>(sizeof(baseUtf8)),
                                                    nullptr, nullptr);
            const char *moduleName = (utf8Len > 0 && baseUtf8[0] != '\0') ? baseUtf8 : "?";
            const auto baseAddr = static_cast<DWORD64>(reinterpret_cast<uintptr_t>(module));
            const unsigned long long rva =
                pcs[i] >= baseAddr ? static_cast<unsigned long long>(pcs[i] - baseAddr) : 0ULL;
            written = std::snprintf(line, sizeof(line), "  #%02u 0x%016llx  %s+0x%llx\r\n", static_cast<unsigned>(i),
                                    static_cast<unsigned long long>(pcs[i]), moduleName, rva);
        } else {
            written = std::snprintf(line, sizeof(line), "  #%02u 0x%016llx  <unknown>\r\n", static_cast<unsigned>(i),
                                    static_cast<unsigned long long>(pcs[i]));
        }
        if (written <= 0) {
            break;
        }
        const size_t lineLen = std::min(static_cast<size_t>(written), sizeof(line) - 1);
        if (!appendLine(buffer, capacity, used, line, lineLen)) {
            break;
        }
    }

    return used;
}

} // namespace span::platform
