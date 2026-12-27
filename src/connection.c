#include "connection.h"

#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#include "platform.h"

#define DRAIN_DEADLINE_MS 500

void connectionExtendDeadline(Connection* connection, uint32_t duration_ms) {
    connection->deadline_ms = platformNowMs() + duration_ms;
}

static bool waitFor(const Connection* connection, short events) {
    while ((connection->outlives_exit || !platformExitRequested()) &&
           platformNowMs() < connection->deadline_ms) {
        struct pollfd item = {.fd = connection->fd, .events = events};
        const int ready = poll(&item, 1, EXIT_CHECK_MS);
        if (ready < 0) {
            return false;
        }
        if (ready > 0) {
            return (item.revents & events) != 0;
        }
    }
    return false;
}

static bool wouldBlock(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

bool connectionSend(Connection* connection, const void* data, size_t size) {
    const char* bytes = data;
    size_t sent = 0;
    while (sent < size) {
        if (!waitFor(connection, POLLOUT)) {
            return false;
        }
        const ssize_t count = send(connection->fd, bytes + sent, size - sent, MSG_DONTWAIT);
        if (count > 0) {
            sent += (size_t)count;
        } else if (count == 0 || !wouldBlock()) {
            return false;
        }
    }
    return true;
}

size_t connectionReceive(Connection* connection, void* out, size_t size) {
    if (connection->pending_size > 0) {
        const size_t count = size < connection->pending_size ? size : connection->pending_size;
        memcpy(out, connection->pending, count);
        connection->pending += count;
        connection->pending_size -= count;
        return count;
    }
    while (waitFor(connection, POLLIN)) {
        const ssize_t count = recv(connection->fd, out, size, MSG_DONTWAIT);
        if (count > 0) {
            return (size_t)count;
        }
        if (count == 0 || !wouldBlock()) {
            return 0;
        }
    }
    return 0;
}

bool connectionSendHead(Connection* connection, const char* status,
                        const char* content_type, uint64_t body_size) {
    char head[256];
    const int size = snprintf(head, sizeof(head),
                              "HTTP/1.1 %s\r\n"
                              "Content-Type: %s\r\n"
                              "Content-Length: %" PRIu64 "\r\n"
                              "Cache-Control: no-store\r\n"
                              "Connection: close\r\n\r\n",
                              status, content_type, body_size);
    return size > 0 && (size_t)size < sizeof(head) &&
           connectionSend(connection, head, (size_t)size);
}

void connectionSendJson(Connection* connection, const char* status,
                        const char* body, size_t size) {
    if (connectionSendHead(connection, status, "application/json", size)) {
        (void)connectionSend(connection, body, size);
    }
}

void connectionSendError(Connection* connection, const char* status,
                         const char* code, const char* message) {
    char body[256];
    const int size = snprintf(body, sizeof(body),
                              "{\"error\":{\"code\":\"%s\",\"message\":\"%s\"}}",
                              code, message);
    if (size > 0 && (size_t)size < sizeof(body)) {
        connectionSendJson(connection, status, body, (size_t)size);
    }
}

void connectionFinish(Connection* connection) {
    /* Closing with unread input resets the connection, which can discard the
     * answer before the client reads it. Read until the client closes. */
    char discarded[512];
    connectionExtendDeadline(connection, DRAIN_DEADLINE_MS);
    connection->pending_size = 0;
    if (shutdown(connection->fd, SHUT_WR) != 0) {
        return;
    }
    while (connectionReceive(connection, discarded, sizeof(discarded)) > 0) {
    }
}
