#ifndef FRED_BINNY_H
#define FRED_BINNY_H
#include "agent.h"
/* Binny, the workbench for taking programs apart, started and stopped from Fred's page. */
void binny_init(const EngineConfig *fred);
/* state: off, starting, on or stopping. ours: this Fred started it. project: whose files it was
 * given. said: what the script had to say. failed: it ended by itself. */
void binny_state(Json *o);
/* With a folder, which Binny can only take when it starts, one that runs without it starts anew.
 * NULL, or why not. */
const char *binny_start(const char *project, const char *folder);
void binny_stop(void);
#endif
