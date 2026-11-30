#pragma once

#include <QString>

#include <memory>

namespace span::platform {

class InstanceLock final {
public:
    InstanceLock();
    ~InstanceLock();

    InstanceLock(const InstanceLock &) = delete;
    InstanceLock &operator=(const InstanceLock &) = delete;

    bool tryAcquire(const QString &name);
    void release();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace span::platform
