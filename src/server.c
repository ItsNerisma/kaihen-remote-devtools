#include "server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "actions.h"
#include "connection.h"
#include "cpu.h"
#include "files.h"
#include "http.h"
#include "input.h"
#include "memory.h"
#include "platform.h"
#include "sw2log.h"
#include "video.h"

#define HEAD_DEADLINE_MS 2000
#define LISTEN_RETRY_MS 1000
/* A listener can go silent after sleep or a network change without reporting
 * an error, so an idle one is replaced regularly. */
#define LISTENER_MAX_AGE_MS 30000
#define SCREENSHOT_SEND_MS 10000
#define SCREENSHOT_MAX_BYTES 0x200000

/* Static because the main thread's stack is small. The body holds the longest
 * inventory: 160 names whose every byte needs a six-character escape. */
static char g_head[4096];
static char g_body[80 * 1024];
static Inventory g_inventory;

static int openListener(uint16_t port) {
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return -1;
    }
    const int reuse = 1;
    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) != 0 ||
        bind(fd, (const struct sockaddr*)&address, sizeof(address)) != 0 ||
        listen(fd, 4) != 0) {
        const int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    return fd;
}

typedef enum {
    HeadRead_Ok,
    HeadRead_TooLarge,
    HeadRead_Lost,
} HeadRead;

/* Leaves the body bytes that follow the head in connection->pending. */
static HeadRead readHead(Connection* connection) {
    size_t length = 0;
    while (length < sizeof(g_head) - 1) {
        const size_t count =
            connectionReceive(connection, g_head + length, sizeof(g_head) - 1 - length);
        if (count == 0) {
            return HeadRead_Lost;
        }
        length += count;
        g_head[length] = '\0';
        const char* end = strstr(g_head, "\r\n\r\n");
        if (end != NULL) {
            connection->pending = end + 4;
            connection->pending_size = length - (size_t)(end + 4 - g_head);
            return HeadRead_Ok;
        }
    }
    return HeadRead_TooLarge;
}

static void sendInventory(Connection* connection, const HttpRequest* request) {
    (void)request;
    memset(&g_inventory, 0, sizeof(g_inventory));
    platformReadInventory(&g_inventory);
    const size_t size = inventoryWriteJson(&g_inventory, g_body, sizeof(g_body));
    if (size == 0) {
        connectionSendError(connection, "500 Internal Server Error", "response_too_large",
                            "The plugin list does not fit in a response.");
        return;
    }
    connectionSendJson(connection, "200 OK", g_body, size);
}

static void sendScreenshot(Connection* connection, const HttpRequest* request) {
    (void)request;
    char message[128];
    size_t size = 0;
    if (videoIsRecording()) {
        connectionSendError(connection, "409 Conflict", "video_running",
                            "A screenshot is not possible during a video.");
        return;
    }
    void* image = malloc(SCREENSHOT_MAX_BYTES);
    if (image == NULL) {
        connectionSendError(connection, "503 Service Unavailable", "capture_failed",
                            "Not enough memory for a screenshot.");
        return;
    }
    const bool captured =
        platformCaptureScreen(image, SCREENSHOT_MAX_BYTES, &size, message, sizeof(message));
    connectionExtendDeadline(connection, SCREENSHOT_SEND_MS);
    if (!captured) {
        connectionSendError(connection, "503 Service Unavailable", "capture_failed", message);
    } else if (connectionSendHead(connection, "200 OK", "image/jpeg", size)) {
        connectionSend(connection, image, size);
    }
    free(image);
}

typedef struct {
    const char* method;
    const char* path;
    void (*handle)(Connection* connection, const HttpRequest* request);
} Route;

static const Route g_routes[] = {
    {"GET", "/api/v1/plugins", sendInventory},
    {"POST", "/api/v1/plugins/action", actionsRun},
    {"GET", "/api/v1/files", filesDownload},
    {"PUT", "/api/v1/files", filesUpload},
    {"DELETE", "/api/v1/files", filesDelete},
    {"GET", "/api/v1/memory/info", memoryInfoHandle},
    {"GET", "/api/v1/memory/read", memoryReadHandle},
    {"GET", "/api/v1/fs-heap/info", fsHeapInfoHandle},
    {"GET", "/api/v1/fs-heap/read", fsHeapReadHandle},
    {"GET", "/api/v1/cpu", cpuHandle},
    {"POST", "/api/v1/screenshot", sendScreenshot},
    {"POST", "/api/v1/input", inputHandle},
    {"POST", "/api/v1/input/disconnect", inputDisconnectHandle},
    {"POST", "/api/v1/video", videoStart},
    {"POST", "/api/v1/video/stop", videoStop},
};

static void dispatch(Connection* connection, const HttpRequest* request) {
    bool path_exists = false;
    for (size_t i = 0; i < sizeof(g_routes) / sizeof(g_routes[0]); i++) {
        const Route* route = &g_routes[i];
        if (strcmp(request->path, route->path) != 0) {
            continue;
        }
        path_exists = true;
        if (strcmp(request->method, route->method) != 0) {
            continue;
        }
        /* A web page open on the PC can send simple requests to the console.
         * It cannot add this header without a CORS approval, which this server
         * never gives. */
        if (strcmp(route->method, "GET") != 0 && !request->from_cli) {
            connectionSendError(connection, "403 Forbidden", "invalid_request",
                                "The X-Kaihen-Remote-Devtools header is missing.");
            return;
        }
        route->handle(connection, request);
        return;
    }
    if (path_exists) {
        connectionSendError(connection, "405 Method Not Allowed", "invalid_request",
                            "This method is not allowed here.");
    } else {
        connectionSendError(connection, "404 Not Found", "feature_unavailable",
                            "This plugin version does not provide that function.");
    }
}

/* Closes the socket, unless a video takes it over. */
static void serveClient(int fd) {
    Connection connection = {.fd = fd};
    connectionExtendDeadline(&connection, HEAD_DEADLINE_MS);
    HttpRequest request;
    switch (readHead(&connection)) {
    case HeadRead_Lost:
        close(fd);
        return;
    case HeadRead_TooLarge:
        connectionSendError(&connection, "431 Request Header Fields Too Large",
                            "invalid_request", "The request headers are too large.");
        break;
    case HeadRead_Ok:
        if (httpParseHead(g_head, &request)) {
            dispatch(&connection, &request);
        } else {
            connectionSendError(&connection, "400 Bad Request", "invalid_request",
                                "The request is not valid HTTP/1.x.");
        }
        break;
    }
    if (connection.fd >= 0) {
        connectionFinish(&connection);
        close(connection.fd);
    }
}

/* Serves clients from one listener until it fails, gets old or must exit. */
static void serveListener(int listener) {
    const uint64_t opened_ms = platformNowMs();
    while (!platformExitRequested()) {
        struct pollfd item = {.fd = listener, .events = POLLIN};
        const int ready = poll(&item, 1, EXIT_CHECK_MS);
        if (ready < 0 || (ready > 0 && (item.revents & POLLIN) == 0)) {
            return;
        }
        if (ready == 0) {
            if (platformNowMs() - opened_ms >= LISTENER_MAX_AGE_MS) {
                return;
            }
            continue;
        }
        /* Unused, but libounce passes both pointers on without checking them. */
        struct sockaddr_in peer;
        socklen_t peer_size = sizeof(peer);
        const int client = accept(listener, (struct sockaddr*)&peer, &peer_size);
        if (client < 0) {
            return;
        }
        serveClient(client);
    }
}

void serverRun(uint16_t port) {
    // Log each change of state once: the listener is reopened all the time.
    int last_error = -1;
    while (!platformExitRequested()) {
        const int listener = openListener(port);
        const int error = listener < 0 ? errno : 0;
        if (error != last_error) {
            logLine("server: port %u listen errno=%d", (unsigned)port, error);
            last_error = error;
        }
        if (listener < 0) {
            platformSleepMs(LISTEN_RETRY_MS);
            continue;
        }
        serveListener(listener);
        close(listener);
    }
    inputExit();
    videoExit();
}
