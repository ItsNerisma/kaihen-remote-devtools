#include "video_probe.h"
#include "video_sender.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH2__
#include <switch.h>
#endif

#include "encode_jpeg.h"
#include "platform.h"
#include "sw2log.h"

#define DURATION_MS 10000u
#define JPEG_BYTES 0x100000u
#define PART_BYTES 160u
#define PACKET_BYTES (PART_BYTES + JPEG_BYTES + 2)

static bool sendPart(Connection* connection, VideoSender* sender, uint8_t* payload, size_t size,
                     unsigned index, unsigned ready_ms) {
    char part[PART_BYTES];
    const int length = snprintf(part, sizeof(part), "--vi2\r\nContent-Type: %s\r\n"
        "Content-Length: %zu\r\nX-Index: %u\r\nX-Ready-Ms: %u\r\n\r\n",
        sender ? "application/x-vi2-delta" : "image/jpeg", size, index, ready_ms);
    if (length <= 0 || (size_t)length >= sizeof(part)) {
        return false;
    }
    // One socket write even for unchanged frames, without moving the JPEG.
    memcpy(payload - length, part, length);
    memcpy(payload + size, "\r\n", 2);
    if (sender) {
        return submitPacket(sender, payload - length, length + size + 2);
    }
    connectionExtendDeadline(connection, 1000);
    return connectionSend(connection, payload - length, length + size + 2);
}

/* The last VI2 surface is still ours. Reuse the idle JPEG packet to strip
 * row padding; only visible Y and UV samples belong in the raw file. */
static bool sendReference(Connection* connection, const uint8_t* pixels, uint8_t* packet,
                          unsigned index, unsigned ready_ms) {
    const unsigned rows = CAPTURE_HEIGHT * 3 / 2;
    char part[PART_BYTES];
    const int length = snprintf(part, sizeof(part), "--vi2\r\nContent-Type: application/x-nv12\r\n"
        "Content-Length: %u\r\nX-Index: %u\r\nX-Ready-Ms: %u\r\n\r\n",
        rows * CAPTURE_WIDTH, index, ready_ms);
    connectionExtendDeadline(connection, 3000);
    if (length <= 0 || (size_t)length >= sizeof(part) || !connectionSend(connection, part, length)) {
        return false;
    }
    size_t used = 0;
    for (unsigned row = 0; row < rows; row++) {
        memcpy(packet + used, pixels + row * CAPTURE_STRIDE_BYTES, CAPTURE_WIDTH);
        used += CAPTURE_WIDTH;
        if (row + 1 == rows || used + CAPTURE_WIDTH > JPEG_BYTES) {
            if (!connectionSend(connection, packet, used)) {
                return false;
            }
            used = 0;
        }
    }
    return connectionSend(connection, "\r\n", 2);
}

typedef struct {
    const uint8_t* pixels;
    unsigned index;
    unsigned ready_ms;
} Frame;

typedef struct {
    Connection* connection;
    VideoSender* sender;
    VideoEncoder* encoder;
    uint8_t* packets;
    unsigned fps;
    bool delta;
    unsigned frames;
    unsigned bytes;
    unsigned unchanged;
    unsigned encode_ms;
    unsigned max_encode_ms;
    unsigned capture_ms;
    unsigned max_capture_ms;
    const uint8_t* previous;
    Frame current;
} Recording;

static bool encodeCurrent(Recording* r) {
    const Frame* frame = &r->current;
    const unsigned slot = r->sender ? r->frames % 2 : 0;
    uint8_t* payload = r->packets + slot * PACKET_BYTES + PART_BYTES;
    const uint64_t start = platformNowMs();
    const size_t size = encodeVideoFrame(r->encoder, frame->pixels, r->previous, payload, JPEG_BYTES);
    const unsigned ms = (unsigned)(platformNowMs() - start);
    r->encode_ms += ms;
    if (ms > r->max_encode_ms) r->max_encode_ms = ms;
    if (!size) {
        logLine("video: encoding failed at %u", frame->index);
        return false;
    }
    if (!sendPart(r->connection, r->sender, payload, size, frame->index, frame->ready_ms)) {
        logLine("video: send failed before or at %u", frame->index);
        return false;
    }
    // The sender cannot discard an accepted delta. Any send failure ends the stream.
    r->previous = frame->pixels;
    r->unchanged += size == 2;
    r->bytes += size;
    r->frames++;
    return true;
}

static bool captureFrames(Recording* r, VideoSource source, uint64_t start) {
    unsigned next = 0;
    while (!platformExitRequested()) {
        const uint64_t due = start + (next * 1000 + r->fps - 1) / r->fps;
        uint64_t now = platformNowMs();
        if (now < due) {
            platformSleepMs((uint32_t)(due - now));
            continue;
        }
        if (now - start >= DURATION_MS) {
            // No next request to overlap with the last completed frame.
            return r->current.pixels && (!r->sender || encodeCurrent(r));
        }
        const unsigned index = (unsigned)(now - start) * r->fps / 1000;
        if (!source.begin(source.context)) return false;
        // VI2 writes N while we read N-1 and N-2. Always drain the fence, even on failure.
        const uint64_t requested = platformNowMs();
        const bool ok = !r->sender || !r->current.pixels || encodeCurrent(r);
        const uint64_t waiting = platformNowMs();
        const uint8_t* pixels = source.finish(source.context);
        const uint64_t ready = platformNowMs();
        if (!pixels || !ok) return false;
        const unsigned ms = (unsigned)((requested - now) + (ready - waiting));
        r->capture_ms += ms;
        if (ms > r->max_capture_ms) r->max_capture_ms = ms;
        r->current = (Frame){pixels, index, (unsigned)(ready - start)};
        if (!r->sender && !encodeCurrent(r)) return false;
        next = index + 1;
    }
    return false;
}

static bool sendFrames(Recording* r, VideoSource source, bool diagnostic) {
    Connection* connection = r->connection;
    static const char head[] = "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=vi2\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    static const char end[] = "--vi2--\r\n";
    connectionExtendDeadline(connection, 1000);
    if (!connectionSend(connection, head, sizeof(head) - 1)) {
        return false;
    }
    if (r->delta) {
        r->sender = startSender(connection);
        if (!r->sender) {
            logLine("video: cannot start sender");
            return false;
        }
    }
#ifdef __SWITCH2__
    u64 cpu_start = 0;
    const bool timed = R_SUCCEEDED(svcGetInfo(&cpu_start, InfoType_ThreadTickCount,
                                               CUR_THREAD_HANDLE, TickCountInfo_Total));
#endif
    const uint64_t start = platformNowMs();
    const bool captured = captureFrames(r, source, start);
    const bool sent = !r->sender || finishSender(r->sender);
    r->sender = NULL;
    const unsigned elapsed = (unsigned)(platformNowMs() - start);
#ifdef __SWITCH2__
    u64 cpu_end;
    if (timed && R_SUCCEEDED(svcGetInfo(&cpu_end, InfoType_ThreadTickCount,
                                        CUR_THREAD_HANDLE, TickCountInfo_Total))) {
        logLine("video: recording thread CPU ms=%u", (unsigned)(armTicksToNs(cpu_end - cpu_start) / 1000000));
    }
#endif
    logLine("video: fps=%u frames=%u unchanged=%u bytes=%u elapsed_ms=%u",
            r->fps, r->frames, r->unchanged, r->bytes, elapsed);
    logLine("video: capture_unhidden_ms=%u max_unhidden_ms=%u encode_ms=%u max_encode_ms=%u",
            r->capture_ms, r->max_capture_ms, r->encode_ms, r->max_encode_ms);
    if (!captured || !sent || platformExitRequested()) {
        return false;
    }
    if (diagnostic) {
        if (!sendReference(connection, r->current.pixels, r->packets, r->current.index, r->current.ready_ms)) {
            return false;
        }
        logLine("video: NV12 reference index=%u ready_ms=%u", r->current.index, r->current.ready_ms);
    }
    connectionExtendDeadline(connection, 1000);
    return connectionSend(connection, end, sizeof(end) - 1);
}

bool streamVideo(Connection* connection, VideoSource source, const HttpRequest* request) {
    VideoMode mode = MJPEG_720;
    const bool diagnostic = strcmp(request->path, "/api/v1/video-diagnostic") == 0;
    const bool fast = strcmp(request->path, "/api/v1/video-delta-60") == 0;
    if (diagnostic || strcmp(request->path, "/api/v1/video-delta-1080") == 0) {
        mode = DELTA_1080;
    } else if (fast || strcmp(request->path, "/api/v1/video-delta") == 0) {
        mode = DELTA_720;
    }
    logLine("video: %s height=%u", mode == MJPEG_720 ? "mjpeg" : "delta", mode == DELTA_1080 ? 1080u : 720u);
    Recording recording = {
        .connection = connection,
        .fps = mode == MJPEG_720 ? 15 : (fast ? 60 : 30),
        .delta = mode != MJPEG_720,
        .encoder = openVideoEncoder(mode),
        .packets = malloc((mode == MJPEG_720 ? 1 : 2) * PACKET_BYTES),
    };
    bool complete = false;
    if (!recording.encoder || !recording.packets) {
        connectionSendError(connection, "503 Service Unavailable", "capture_failed",
                            "Not enough memory to encode video.");
    } else {
        complete = sendFrames(&recording, source, diagnostic);
    }
    free(recording.packets);
    closeVideoEncoder(recording.encoder);
    return complete;
}
