#pragma once

#include <stdbool.h>

#include "connection.h"
#include "http.h"

/* Records the screen on a thread of its own, so that the server keeps answering
 * other requests. Call these functions from the server's thread only. */

/* POST /api/v1/video?mode=1080p30 or 720p60. The answer lasts as long as the video.
 * If the recording starts, takes over the socket and sets connection->fd to -1. */
void videoStart(Connection* connection, const HttpRequest* request);

/* POST /api/v1/video/stop. Answers without waiting for the last frame. */
void videoStop(Connection* connection, const HttpRequest* request);

/* The capture's memory and VI2 stream cannot be shared with a screenshot or a card.
 * If the video is ending, waits until it has given them back. */
bool videoIsRecording(void);

/* Ends the video, if any, and waits for its thread. */
void videoExit(void);
