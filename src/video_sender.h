#pragma once

#include "connection.h"

typedef struct VideoSender VideoSender;

// Only the sender may use the connection until finishSender returns.
VideoSender* startSender(Connection* connection);

/* Waits for the previous packet, then borrows this one until the next call
 * returns. Alternate two buffers. Never replace a delta already submitted. */
bool submitPacket(VideoSender* sender, const void* packet, size_t bytes);

// Drain the last send and join the thread before releasing either buffer.
bool finishSender(VideoSender* sender);
