#pragma once

#include <QKeySequence>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

namespace span::application {

class WorkspaceSettings;

class ShortcutRegistry final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap terminalBindings READ terminalBindings NOTIFY bindingsChanged FINAL)
    Q_PROPERTY(QVariantMap applicationBindings READ applicationBindings NOTIFY bindingsChanged FINAL)
    Q_PROPERTY(bool commandKey READ commandKey CONSTANT FINAL)
    Q_PROPERTY(bool nativeMenuBar READ nativeMenuBar CONSTANT FINAL)
    Q_PROPERTY(int revision READ revision NOTIFY bindingsChanged FINAL)

public:
    enum class Scope { Global, Terminal, Editor, GitLog };

    struct Action {
        const char *id;
        const char *group;
        Scope scope;
        const char *ctrlDefault;
        const char *commandDefault;
    };

    explicit ShortcutRegistry(WorkspaceSettings *state, QObject *parent = nullptr);

    static const QVector<Action> &actions();

    Q_INVOKABLE QString sequence(const QString &id) const;
    Q_INVOKABLE QString nativeText(const QString &id) const;
    Q_INVOKABLE QString defaultSequence(const QString &id) const;
    Q_INVOKABLE QVariantList catalog() const;
    Q_INVOKABLE QVariantMap setBinding(const QString &id, const QString &sequence);
    Q_INVOKABLE void resetBinding(const QString &id);
    Q_INVOKABLE void resetAll();
    Q_INVOKABLE bool matches(const QString &id, int key, int modifiers) const;
    Q_INVOKABLE QString sequenceFromKey(int key, int modifiers) const;

    QVariantMap terminalBindings() const;
    QVariantMap applicationBindings() const;
    bool commandKey() const;
    bool nativeMenuBar() const;
    int revision() const { return m_revision; }

    static bool isAcceptable(const QKeySequence &sequence);

signals:
    void bindingsChanged();

private:
    static const Action *find(const QString &id);
    static QKeySequence defaultOf(const Action &action);
    QVariantMap bindingsIn(Scope scope) const;
    QKeySequence effective(const Action &action) const;
    static bool scopesOverlap(Scope left, Scope right);

    WorkspaceSettings *m_state = nullptr;
    int m_revision = 0;
};

}
