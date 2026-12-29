#include "worker.h"

#include <stdlib.h>
#ifndef __SWITCH2__
#include <errno.h>
#include <pthread.h>
#endif

#include "sw2log.h"

#define STACK_BYTES 0x10000

struct Worker {
#ifdef __SWITCH2__
    Thread thread;
#else
    pthread_t thread;
#endif
    void (*run)(void* context);
    void* context;
};

#ifdef __SWITCH2__
Worker* workerStart(void (*run)(void* context), void* context) {
    Worker* worker = calloc(1, sizeof(*worker));
    if (worker == NULL) {
        return NULL;
    }
    s32 priority;
    Result rc = svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    if (R_SUCCEEDED(rc)) {
        rc = threadCreate(&worker->thread, run, context, NULL, STACK_BYTES, priority, -2);
    }
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&worker->thread);
        if (R_SUCCEEDED(rc)) {
            return worker;
        }
        threadClose(&worker->thread);
    }
    logLine("worker: start failed rc=0x%08x", (unsigned)rc);
    free(worker);
    return NULL;
}

void workerJoin(Worker* worker) {
    Result rc = threadWaitForExit(&worker->thread);
    if (R_SUCCEEDED(rc)) {
        rc = threadClose(&worker->thread);
    }
    if (R_FAILED(rc)) {
        // The thread may still use its description, so leave it allocated.
        logLine("worker: close failed rc=0x%08x", (unsigned)rc);
        return;
    }
    free(worker);
}
#else
static void* runOnHost(void* context) {
    Worker* worker = context;
    worker->run(worker->context);
    return NULL;
}

Worker* workerStart(void (*run)(void* context), void* context) {
    Worker* worker = calloc(1, sizeof(*worker));
    if (worker == NULL) {
        return NULL;
    }
    worker->run = run;
    worker->context = context;
    if (pthread_create(&worker->thread, NULL, runOnHost, worker) != 0) {
        free(worker);
        return NULL;
    }
    return worker;
}

void workerJoin(Worker* worker) {
    if (pthread_join(worker->thread, NULL) != 0) abort();
    free(worker);
}

void semaphoreInit(Semaphore* s, unsigned count) {
    if (sem_init(s, 0, count) != 0) abort();
}

void semaphoreWait(Semaphore* s) {
    while (sem_wait(s) != 0) {
        if (errno != EINTR) abort();
    }
}

void semaphoreSignal(Semaphore* s) {
    if (sem_post(s) != 0) abort();
}
#endif
