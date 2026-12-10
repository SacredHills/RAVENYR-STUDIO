#pragma once
#include "core/McpServer.h"

namespace ff
{
class SessionController;
class ProjectDocument;
/** The tools an AI assistant gets over MCP: look at the project, balance it (volume, pan, mute, solo, sends), measure it (levels,
    loudness, tonal balance), and tidy timing (find drum hits, line a multitrack kit up to the grid). Every change is one undo step. */
void registerDawTools (McpServer&, ProjectDocument&, SessionController&);
}
