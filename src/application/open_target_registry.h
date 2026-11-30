#pragma once

#include <QObject>
#include <QVariantList>

namespace span::application {

class OpenTargetRegistry final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList editors READ editors NOTIFY editorsChanged FINAL)
    Q_PROPERTY(QString fileExplorerIcon READ fileExplorerIcon CONSTANT FINAL)

public:
    explicit OpenTargetRegistry(QObject *parent = nullptr);
    ~OpenTargetRegistry() override;

    QVariantList editors() const;
    QString fileExplorerIcon() const;

    Q_INVOKABLE void refresh();
    Q_INVOKABLE bool openFolderWith(const QString &executable, const QString &folder);
    Q_INVOKABLE bool showInFileExplorer(const QString &folder);

signals:
    void editorsChanged();
    void errorOccurred(const QString &message);

private:
    QVariantList m_editors;
    QString m_fileExplorerIcon;
    bool m_scanning = false;
    bool m_rescan = false;
};

}
