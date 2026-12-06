#include "application/terminal_resource_targets.h"

#include "terminal/api/terminal_manager.h"
#include "terminal/api/terminal_session.h"

#include <utility>

namespace {

ResourceSampleProvider::SessionTarget buildTarget(const span::terminal::TerminalSession &session)
{
    ResourceSampleProvider::SessionTarget target;
    target.id = session.id();
    target.rootPid = session.processId();
    target.jobPids = session.jobProcessIds();
    target.running = session.running();
    return target;
}

} // namespace

QVector<ResourceSampleProvider::SessionTarget> terminalResourceTargets(const span::terminal::TerminalManager &terminals,
                                                                       const QSet<QString> &sessionIds)
{
    QVector<ResourceSampleProvider::SessionTarget> targets;
    if (!sessionIds.isEmpty()) {
        targets.reserve(sessionIds.size());
        for (const QString &sessionId : sessionIds) {
            if (const auto *session = terminals.session(sessionId)) {
                targets.push_back(buildTarget(*session));
            }
        }
        return targets;
    }

    const QList<span::terminal::TerminalSession *> sessions = terminals.sessions();
    targets.reserve(sessions.size());
    for (const auto *session : sessions) {
        if (!session) continue;
        targets.push_back(buildTarget(*session));
    }
    return targets;
}
