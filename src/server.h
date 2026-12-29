#pragma once

#include <stdint.h>

/* cli/src/console.js uses the same port by default. */
#define SERVER_DEFAULT_PORT 8888

/* Serves HTTP requests one at a time until platformExitRequested(). Only a video
 * continues while others are served. The caller
 * initializes sockets first. A failed listener is reopened, not reported. */
void serverRun(uint16_t port);
