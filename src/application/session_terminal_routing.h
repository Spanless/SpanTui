#pragma once

class SessionModel;

namespace span::remote {
class RemoteHostRegistry;
}
namespace span::terminal {
class TerminalManager;
}

namespace span::application {

class ShellProfileRegistry;

void connectSessionTerminals(SessionModel *sessions, span::terminal::TerminalManager *terminals,
                             span::remote::RemoteHostRegistry *remoteHosts, ShellProfileRegistry *shells);

}
