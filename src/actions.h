#pragma once

#include "connection.h"
#include "http.h"

/* POST: runs "action" (start, stop, restart or kill) on the plugin "name",
 * waits for kaiHEN to finish and answers with the state observed afterwards. */
void actionsRun(Connection* connection, const HttpRequest* request);
