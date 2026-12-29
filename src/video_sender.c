#include "video_sender.h"

#include <stdlib.h>

#include "platform.h"
#include "sw2log.h"
#include "worker.h"

/* A short network cut only costs frames. After a longer one, the recording ends. */
#define SEND_DEADLINE_MS 5000

struct VideoSender {
    Worker* worker;
    Semaphore idle;
    Semaphore ready;
    Connection* connection;
    const void* packet;
    size_t bytes;
    bool failed;
    unsigned sent;
    unsigned max_send_ms;
};

/* idle transfers ownership of the packet back to the encoder. On error
 * keep the same handshake so neither thread can be stranded on shutdown. */
static void sendLoop(void* context) {
    VideoSender* sender = context;
    for (;;) {
        semaphoreWait(&sender->ready);
        if (!sender->packet) break;
        const uint64_t start = platformNowMs();
        connectionExtendDeadline(sender->connection, SEND_DEADLINE_MS);
        if (!connectionSend(sender->connection, sender->packet, sender->bytes)) {
            sender->failed = true;
        } else {
            sender->sent++;
        }
        const unsigned ms = (unsigned)(platformNowMs() - start);
        if (ms > sender->max_send_ms) sender->max_send_ms = ms;
        semaphoreSignal(&sender->idle);
    }
}

VideoSender* startSender(Connection* connection) {
    VideoSender* sender = calloc(1, sizeof(*sender));
    if (!sender) return NULL;
    sender->connection = connection;
    semaphoreInit(&sender->idle, 1);
    semaphoreInit(&sender->ready, 0);
    sender->worker = workerStart(sendLoop, sender);
    if (!sender->worker) {
        free(sender);
        return NULL;
    }
    return sender;
}

bool submitPacket(VideoSender* sender, const void* packet, size_t bytes) {
    semaphoreWait(&sender->idle);
    if (sender->failed) {
        semaphoreSignal(&sender->idle);
        return false;
    }
    sender->packet = packet;
    sender->bytes = bytes;
    semaphoreSignal(&sender->ready);
    return true;
}

bool finishSender(VideoSender* sender) {
    semaphoreWait(&sender->idle);
    sender->packet = NULL;
    semaphoreSignal(&sender->ready);
    workerJoin(sender->worker);
    logLine("video: sent=%u max_send_ms=%u", sender->sent, sender->max_send_ms);
    const bool ok = !sender->failed;
    free(sender);
    return ok;
}
