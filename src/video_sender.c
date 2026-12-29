#include "video_sender.h"

#include <stdlib.h>
#ifdef __SWITCH2__
#include <switch.h>
#else
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#endif

#include "platform.h"
#include "sw2log.h"

#ifndef __SWITCH2__
typedef sem_t Semaphore;

static void semaphoreWait(Semaphore* s) {
    while (sem_wait(s) != 0) {
        if (errno != EINTR) abort();
    }
}

static void semaphoreSignal(Semaphore* s) {
    if (sem_post(s) != 0) abort();
}
#endif

struct VideoSender {
#ifdef __SWITCH2__
    Thread thread;
#else
    pthread_t thread;
#endif
    Semaphore idle;
    Semaphore ready;
    Connection* connection;
    const void* packet;
    size_t bytes;
    bool failed;
    unsigned sent;
    unsigned send_ms;
    unsigned max_send_ms;
    unsigned wait_ms;
    unsigned max_wait_ms;
    int cpu_ms;
};

/* idle transfers ownership of the descriptor back to the encoder. On error
 * keep the same handshake so neither thread can be stranded on shutdown. */
static void sendLoop(void* context) {
    VideoSender* sender = context;
#ifdef __SWITCH2__
    u64 start_ticks;
    const bool timed = R_SUCCEEDED(svcGetInfo(&start_ticks, InfoType_ThreadTickCount,
                                               CUR_THREAD_HANDLE, TickCountInfo_Total));
#endif
    for (;;) {
        semaphoreWait(&sender->ready);
        if (!sender->packet) break;
        const uint64_t start = platformNowMs();
        connectionExtendDeadline(sender->connection, 1000);
        if (!connectionSend(sender->connection, sender->packet, sender->bytes)) {
            sender->failed = true;
        } else {
            sender->sent++;
        }
        const unsigned ms = (unsigned)(platformNowMs() - start);
        sender->send_ms += ms;
        if (ms > sender->max_send_ms) sender->max_send_ms = ms;
        semaphoreSignal(&sender->idle);
    }
#ifdef __SWITCH2__
    u64 ticks;
    if (timed && R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount,
                                        CUR_THREAD_HANDLE, TickCountInfo_Total))) {
        sender->cpu_ms = (int)(armTicksToNs(ticks - start_ticks) / 1000000);
    }
#endif
    semaphoreSignal(&sender->idle);
}

#ifndef __SWITCH2__
static void* runOnHost(void* context) {
    sendLoop(context);
    return NULL;
}
#endif

VideoSender* startSender(Connection* connection) {
    VideoSender* sender = calloc(1, sizeof(*sender));
    if (!sender) return NULL;
    sender->connection = connection;
    sender->cpu_ms = -1;
#ifdef __SWITCH2__
    semaphoreInit(&sender->idle, 1);
    semaphoreInit(&sender->ready, 0);
    Result rc = threadCreate(&sender->thread, sendLoop, sender, NULL, 0x8000, 0x32, -2);
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&sender->thread);
        if (R_SUCCEEDED(rc)) return sender;
        threadClose(&sender->thread);
    }
    logLine("video: sender startup failed rc=0x%08x", (unsigned)rc);
#else
    if (sem_init(&sender->idle, 0, 1) == 0) {
        if (sem_init(&sender->ready, 0, 0) == 0) {
            if (pthread_create(&sender->thread, NULL, runOnHost, sender) == 0) return sender;
            sem_destroy(&sender->ready);
        }
        sem_destroy(&sender->idle);
    }
#endif
    free(sender);
    return NULL;
}

bool submitPacket(VideoSender* sender, const void* packet, size_t bytes) {
    const uint64_t start = platformNowMs();
    semaphoreWait(&sender->idle);
    const unsigned ms = (unsigned)(platformNowMs() - start);
    sender->wait_ms += ms;
    if (ms > sender->max_wait_ms) sender->max_wait_ms = ms;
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
#ifdef __SWITCH2__
    // The final acknowledgement ends access to the connection even if the kernel wait fails.
    semaphoreWait(&sender->idle);
    Result rc = threadWaitForExit(&sender->thread);
    if (R_SUCCEEDED(rc)) rc = threadClose(&sender->thread);
    if (R_FAILED(rc)) {
        logLine("video: sender close failed rc=0x%08x", (unsigned)rc);
        sender->failed = true;
    }
#else
    if (pthread_join(sender->thread, NULL) != 0) abort();
    sem_destroy(&sender->ready);
    sem_destroy(&sender->idle);
#endif
    logLine("video: sent=%u send_ms=%u max_send_ms=%u backpressure_ms=%u max_backpressure_ms=%u sender_cpu_ms=%d",
            sender->sent, sender->send_ms, sender->max_send_ms, sender->wait_ms,
            sender->max_wait_ms, sender->cpu_ms);
    const bool ok = !sender->failed;
    free(sender);
    return ok;
}
