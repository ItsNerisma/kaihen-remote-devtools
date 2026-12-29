#include "video.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "encode_jpeg.h"
#include "platform.h"
#include "sw2log.h"
#include "video_sender.h"
#include "worker.h"

/* A detailed 1080p frame can need more than 1 MB. */
#define FRAME_BYTES 0x180000u
#define PART_BYTES 160u
#define PACKET_BYTES (PART_BYTES + FRAME_BYTES + 2)
#define HEAD_DEADLINE_MS 1000

typedef struct {
    Connection connection;
    VideoMode mode;
    unsigned fps;
    VideoEncoder* encoder;
    VideoSender* sender;
    /* One is encoded while the other one is sent. */
    uint8_t* packets;
    const uint8_t* previous;
    unsigned sent;
    unsigned skipped;
    uint64_t bytes;
} Recording;

typedef struct {
    const uint8_t* pixels;
    uint64_t index;
} Frame;

static Recording g_recording;
static Worker* g_worker;
static atomic_bool g_stop;
static atomic_bool g_done;

static bool sendFrame(Recording* r, const Frame* frame) {
    uint8_t* payload = r->packets + r->sent % 2 * PACKET_BYTES + PART_BYTES;
    const size_t size = encodeVideoFrame(r->encoder, frame->pixels, r->previous, payload, FRAME_BYTES);
    if (size == 0) {
        // Too detailed for the buffer. The next frame must not build on this one.
        r->previous = NULL;
        r->skipped++;
        return true;
    }
    char part[PART_BYTES];
    const int length = snprintf(part, sizeof(part),
                                "--vi2\r\nContent-Length: %zu\r\nX-Index: %llu\r\n\r\n",
                                size, (unsigned long long)frame->index);
    if (length <= 0 || (size_t)length >= sizeof(part)) {
        return false;
    }
    // One socket write even for unchanged frames, without moving the JPEG.
    memcpy(payload - length, part, (size_t)length);
    memcpy(payload + size, "\r\n", 2);
    if (!submitPacket(r->sender, payload - length, (size_t)length + size + 2)) {
        return false;
    }
    // The sender never drops an accepted frame, so the next one can build on it.
    r->previous = frame->pixels;
    r->sent++;
    r->bytes += size;
    return true;
}

/* Returns whether the video ended because videoStop asked for it. */
static bool sendFrames(Recording* r) {
    const uint64_t start_ms = platformNowMs();
    uint64_t next = 0;
    Frame current = {0};
    while (!platformExitRequested()) {
        const uint64_t due_ms = start_ms + (next * 1000 + r->fps - 1) / r->fps;
        const uint64_t now_ms = platformNowMs();
        if (atomic_load(&g_stop)) {
            return current.pixels == NULL || sendFrame(r, &current);
        }
        if (now_ms < due_ms) {
            platformSleepMs((uint32_t)(due_ms - now_ms));
            continue;
        }
        const uint64_t index = (now_ms - start_ms) * r->fps / 1000;
        if (!platformVideoBegin()) {
            return false;
        }
        /* The console writes one frame while we read the two before it. Always wait for
         * it, even after a failure. */
        const bool sent = current.pixels == NULL || sendFrame(r, &current);
        const uint8_t* pixels = platformVideoFinish();
        if (!sent || pixels == NULL) {
            return false;
        }
        current = (Frame){pixels, index};
        next = index + 1;
    }
    return false;
}

static void streamVideo(Recording* r) {
    static const char head[] = "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=vi2\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    static const char end[] = "--vi2--\r\n";
    connectionExtendDeadline(&r->connection, HEAD_DEADLINE_MS);
    if (!connectionSend(&r->connection, head, sizeof(head) - 1)) {
        return;
    }
    r->sender = startSender(&r->connection);
    if (r->sender == NULL) {
        return;
    }
    const uint64_t start_ms = platformNowMs();
    const bool stopped = sendFrames(r);
    const bool sent = finishSender(r->sender);
    logLine("video: stopped=%d sent=%u skipped=%u bytes=%llu time=%llu ms", stopped, r->sent,
            r->skipped, (unsigned long long)r->bytes,
            (unsigned long long)(platformNowMs() - start_ms));
    if (stopped && sent) {
        connectionExtendDeadline(&r->connection, HEAD_DEADLINE_MS);
        (void)connectionSend(&r->connection, end, sizeof(end) - 1);
    }
}

static void record(void* context) {
    Recording* r = context;
    r->encoder = openVideoEncoder(r->mode);
    r->packets = malloc(2 * PACKET_BYTES);
    char message[128] = "Not enough memory to record a video.";
    if (r->encoder != NULL && r->packets != NULL && platformVideoOpen(message, sizeof(message))) {
        streamVideo(r);
        platformVideoClose();
    } else {
        connectionExtendDeadline(&r->connection, HEAD_DEADLINE_MS);
        connectionSendError(&r->connection, "503 Service Unavailable", "capture_failed", message);
    }
    free(r->packets);
    closeVideoEncoder(r->encoder);
    connectionFinish(&r->connection);
    close(r->connection.fd);
    atomic_store(&g_done, true);
}

bool videoIsRecording(void) {
    if (g_worker != NULL && (atomic_load(&g_stop) || atomic_load(&g_done))) {
        workerJoin(g_worker);
        g_worker = NULL;
    }
    return g_worker != NULL;
}

void videoStart(Connection* connection, const HttpRequest* request) {
    char mode[16];
    const bool found = httpQueryGet(request->query, "mode", mode, sizeof(mode));
    const bool fast = found && strcmp(mode, "720p60") == 0;
    if (!fast && !(found && strcmp(mode, "1080p30") == 0)) {
        connectionSendError(connection, "400 Bad Request", "invalid_request",
                            "The video mode must be 1080p30 or 720p60.");
        return;
    }
    if (videoIsRecording()) {
        connectionSendError(connection, "409 Conflict", "video_running",
                            "The console is already recording a video.");
        return;
    }
    platformVideoPrepare();
    g_recording = (Recording){
        .connection = *connection,
        .mode = fast ? DELTA_720 : DELTA_1080,
        .fps = fast ? 60 : 30,
    };
    // The pending bytes are in the server's buffer, which the next request overwrites.
    g_recording.connection.pending_size = 0;
    atomic_store(&g_stop, false);
    atomic_store(&g_done, false);
    g_worker = workerStart(record, &g_recording);
    if (g_worker == NULL) {
        connectionSendError(connection, "503 Service Unavailable", "capture_failed",
                            "Not enough memory to record a video.");
        return;
    }
    connection->fd = -1;
}

void videoStop(Connection* connection, const HttpRequest* request) {
    (void)request;
    const char* body = videoIsRecording() ? "{\"stopped\":true}" : "{\"stopped\":false}";
    atomic_store(&g_stop, true);
    connectionSendJson(connection, "200 OK", body, strlen(body));
}

void videoExit(void) {
    atomic_store(&g_stop, true);
    (void)videoIsRecording();
}
