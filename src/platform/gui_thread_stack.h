#pragma once

#include <cstddef>
#include <memory>

namespace span::platform {

struct GuiThreadStackTarget;

// Captures an OS handle for the calling thread (call on the GUI thread).
std::shared_ptr<GuiThreadStackTarget> captureCurrentThreadStackTarget();

// Samples the target thread's call stack from a watchdog thread into `buffer`
// (NUL-terminated, returns bytes written). Zero heap allocation or lock
// acquisition while the target thread is suspended.
size_t sampleThreadStack(const GuiThreadStackTarget *target, char *buffer, size_t capacity) noexcept;

} // namespace span::platform
