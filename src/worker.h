#pragma once

#include <stdbool.h>
#ifdef __SWITCH2__
#include <switch.h>
#else
#include <semaphore.h>
#endif

/* A thread, on the console or on the PC for the tests. */
typedef struct Worker Worker;

/* Returns NULL on failure. context must stay valid until workerJoin returns. */
Worker* workerStart(void (*run)(void* context), void* context);

/* Waits for run to return, then frees the worker. */
void workerJoin(Worker* worker);

#ifndef __SWITCH2__
/* The part of libounce's semaphores that the video code uses. */
typedef sem_t Semaphore;
void semaphoreInit(Semaphore* s, unsigned count);
void semaphoreWait(Semaphore* s);
void semaphoreSignal(Semaphore* s);
#endif
