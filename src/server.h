#pragma once

#include <stdint.h>

/* cli/src/console.js uses the same port by default. */
#ifdef VI2_PROBE
#define SERVER_DEFAULT_PORT 8890
#else
#define SERVER_DEFAULT_PORT 8888
#endif

/* Serves HTTP requests one at a time until platformExitRequested(). The caller
 * initializes sockets first. A failed listener is reopened, not reported. */
void serverRun(uint16_t port);
