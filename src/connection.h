#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* How often waits stop to check for an exit request. HEN reports a plugin as
 * stuck five seconds after asking it to exit. */
#define EXIT_CHECK_MS 250

/* One client. Every call gives up at the deadline, on a socket error or when
 * the plugin must exit (unless outlives_exit is set), and then returns false or zero. */
typedef struct {
    int fd;
    uint64_t deadline_ms;
    /* Keep going after an exit request, until the deadline. */
    bool outlives_exit;
    /* Body bytes that arrived with the request head. */
    const char* pending;
    size_t pending_size;
} Connection;

void connectionExtendDeadline(Connection* connection, uint32_t duration_ms);
bool connectionSend(Connection* connection, const void* data, size_t size);
/* Returns between 1 and size bytes, or zero. */
size_t connectionReceive(Connection* connection, void* out, size_t size);

/* status is the code and reason, such as "200 OK". */
bool connectionSendHead(Connection* connection, const char* status,
                        const char* content_type, uint64_t body_size);
void connectionSendJson(Connection* connection, const char* status,
                        const char* body, size_t size);
/* code and message must not need JSON escaping. */
void connectionSendError(Connection* connection, const char* status,
                         const char* code, const char* message);

/* Lets the client read the answer before the caller closes the socket. */
void connectionFinish(Connection* connection);
