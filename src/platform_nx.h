#pragma once

#include <switch.h>

/* exit_event is borrowed and must stay open while the server runs. */
void platformSetExitEvent(Handle exit_event);
