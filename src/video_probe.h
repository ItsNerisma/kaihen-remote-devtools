#pragma once

#include "connection.h"
#include "http.h"

// One 10-second recording per request. The regular devtools listener stays independent.
void sendVideoProbe(Connection* connection, const HttpRequest* request);

/* One in-flight capture. begin must leave the last two completed frames
 * readable until finish. Every successful begin requires exactly one finish. */
typedef struct {
    void* context;
    bool (*begin)(void* context);
    const uint8_t* (*finish)(void* context);
} VideoSource;

bool streamVideo(Connection* connection, VideoSource source, const HttpRequest* request);
