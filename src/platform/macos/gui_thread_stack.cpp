#include "platform/gui_thread_stack.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>

#if defined(__has_include)
#if __has_include(<ptrauth.h>)
#include <ptrauth.h>
#endif
#endif

namespace span::platform {
namespace {

constexpr size_t kMaxStackFrames = 48;
constexpr size_t kFormatLineCapacity = 512;

uintptr_t stripPointerAuth(uintptr_t addr) noexcept
{
#if defined(__has_feature)
#if __has_feature(ptrauth_returns)
    return reinterpret_cast<uintptr_t>(ptrauth_strip(reinterpret_cast<void *>(addr), ptrauth_key_return_address));
#else
    constexpr uintptr_t kUserAddressMask = 0x00007fffffffffffULL;
    return addr & kUserAddressMask;
#endif
#else
    constexpr uintptr_t kUserAddressMask = 0x00007fffffffffffULL;
    return addr & kUserAddressMask;
#endif
}

const char *pathBaseName(const char *path) noexcept
{
    if (!path || !path[0]) {
        return "?";
    }
    const char *slash = std::strrchr(path, '/');
    return (slash && slash[1]) ? slash + 1 : path;
}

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
    pthread_t pthread = nullptr;
    mach_port_t machThread = MACH_PORT_NULL;
    uintptr_t stackBottom = 0;
    uintptr_t stackTop = 0;

    ~GuiThreadStackTarget()
    {
        if (MACH_PORT_VALID(machThread)) {
            mach_port_deallocate(mach_task_self(), machThread);
        }
    }
};

std::shared_ptr<GuiThreadStackTarget> captureCurrentThreadStackTarget()
{
    auto target = std::make_shared<GuiThreadStackTarget>();
    target->pthread = pthread_self();
    target->machThread = mach_thread_self();
    const uintptr_t top = reinterpret_cast<uintptr_t>(pthread_get_stackaddr_np(target->pthread));
    const size_t size = pthread_get_stacksize_np(target->pthread);
    target->stackTop = top;
    target->stackBottom = (top >= size) ? (top - size) : 0;
    return target;
}

size_t sampleThreadStack(const GuiThreadStackTarget *target, char *buffer, size_t capacity) noexcept
{
    if (!buffer || capacity == 0) {
        return 0;
    }
    buffer[0] = '\0';
    if (!target || capacity <= 1 || !MACH_PORT_VALID(target->machThread)) {
        return 0;
    }
    if (pthread_equal(pthread_self(), target->pthread) != 0) {
        return 0;
    }

    if (thread_suspend(target->machThread) != KERN_SUCCESS) {
        return 0;
    }

    uintptr_t pcs[kMaxStackFrames] = {};
    size_t frameCount = 0;

    arm_thread_state64_t state{};
    mach_msg_type_number_t stateCount = ARM_THREAD_STATE64_COUNT;
    const kern_return_t kr =
        thread_get_state(target->machThread, ARM_THREAD_STATE64, reinterpret_cast<thread_state_t>(&state), &stateCount);
    if (kr == KERN_SUCCESS) {
        const uintptr_t pc = stripPointerAuth(static_cast<uintptr_t>(arm_thread_state64_get_pc(state)));
        if (pc != 0) {
            pcs[frameCount++] = pc;
        }

        if (target->stackBottom != 0 && target->stackTop >= target->stackBottom + 2 * sizeof(uintptr_t)) {
            const uintptr_t maxFp = target->stackTop - 2 * sizeof(uintptr_t);
            uintptr_t fp = static_cast<uintptr_t>(arm_thread_state64_get_fp(state));
            while (frameCount < kMaxStackFrames && fp != 0 && (fp & 0x7u) == 0 && fp >= target->stackBottom
                   && fp <= maxFp) {
                uintptr_t frame[2] = {};
                std::memcpy(frame, reinterpret_cast<const void *>(fp), sizeof(frame));
                const uintptr_t nextFp = frame[0];
                const uintptr_t lr = stripPointerAuth(frame[1]);
                if (lr != 0) {
                    pcs[frameCount++] = lr;
                }
                if (nextFp <= fp) {
                    break;
                }
                fp = nextFp;
            }
        }
    }

    // Resume the target thread immediately before any symbol lookup or formatting.
    thread_resume(target->machThread);

    if (frameCount == 0) {
        return 0;
    }

    size_t used = 0;
    static constexpr char kHeader[] = "Stack (mach_thread):\r\n";
    if (!appendLine(buffer, capacity, used, kHeader, sizeof(kHeader) - 1)) {
        return 0;
    }

    char line[kFormatLineCapacity] = {};
    for (size_t i = 0; i < frameCount; ++i) {
        Dl_info info{};
        const void *addr = reinterpret_cast<const void *>(pcs[i]);
        int written = 0;
        if (dladdr(addr, &info) != 0) {
            const char *image = pathBaseName(info.dli_fname);
            const char *symbol = (info.dli_sname && info.dli_sname[0]) ? info.dli_sname : "<unknown>";
            const uintptr_t base = reinterpret_cast<uintptr_t>(info.dli_saddr ? info.dli_saddr : info.dli_fbase);
            const unsigned long long offset = pcs[i] >= base ? static_cast<unsigned long long>(pcs[i] - base) : 0ULL;
            written =
                std::snprintf(line, sizeof(line), "  #%02u 0x%016llx  %s %s + 0x%llx\r\n", static_cast<unsigned>(i),
                              static_cast<unsigned long long>(pcs[i]), image, symbol, offset);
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
