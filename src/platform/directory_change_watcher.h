#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

namespace span::platform {

class DirectoryChangeWatcher final : public QObject {
    Q_OBJECT

public:
    enum class WatchScope {
        ContentAndNames,
        NamesOnly,
    };

    explicit DirectoryChangeWatcher(QObject *parent = nullptr);
    ~DirectoryChangeWatcher() override;

    bool watch(const QString &root, WatchScope scope = WatchScope::ContentAndNames);
    void stop();
    bool watching() const;

signals:
    // Paths relative to root ('/'); empty means buffer overflow (rescan all).
    void changed(const QStringList &relativePaths);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace span::platform
