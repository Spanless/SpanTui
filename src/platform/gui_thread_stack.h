#pragma once

#include <cstddef>
#include <memory>

namespace span::platform {

struct GuiThreadStackTarget;

std::shared_ptr<GuiThreadStackTarget> captureCurrentThreadStackTarget();

// Lock-free and allocation-free while target is suspended; NUL-terminates buffer.
size_t sampleThreadStack(const GuiThreadStackTarget *target, char *buffer, size_t capacity) noexcept;

} // namespace span::platform
