#pragma once

namespace span::terminal {
class TerminalManager;
}

namespace span::application {

class TaskProgressService;

void connectTerminalHostEvents(span::terminal::TerminalManager *terminals,
                               TaskProgressService *progress);

}
