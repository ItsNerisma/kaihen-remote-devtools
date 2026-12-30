#include "cpu.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "platform.h"

static void sendCpuError(Connection* connection, CpuResult result, const char* message) {
    if (result == CpuResult_Unavailable) {
        connectionSendError(connection, "503 Service Unavailable", "cpu_unavailable",
                            message != NULL && message[0] != '\0'
                                ? message
                                : "CPU sampling is unavailable on this console.");
    } else {
        connectionSendError(connection, "500 Internal Server Error", "cpu_failed",
                            message != NULL && message[0] != '\0'
                                ? message
                                : "Sampling CPU load failed.");
    }
}

void cpuHandle(Connection* connection, const HttpRequest* request) {
    (void)request;
    CpuSample sample = {0};
    char message[128] = {0};
    const CpuResult result = platformCpuSample(&sample, message, sizeof(message));
    if (result != CpuResult_Ok) {
        sendCpuError(connection, result, message);
        return;
    }

    char body[640];
    size_t used = 0;
    const int head = snprintf(body, sizeof(body), "{\"available_cores\":%u,\"cores\":[",
                              (unsigned)sample.available_mask);
    if (head <= 0 || (size_t)head >= sizeof(body)) {
        connectionSendError(connection, "500 Internal Server Error", "response_too_large",
                            "The CPU sample does not fit in a response.");
        return;
    }
    used = (size_t)head;
    for (int core = 0; core < PLATFORM_CPU_CORES; core++) {
        char load[24];
        if ((sample.available_mask & (1u << core)) != 0) {
            snprintf(load, sizeof(load), "%.4f", (double)sample.load[core]);
        } else {
            snprintf(load, sizeof(load), "null");
        }
        const int written = snprintf(body + used, sizeof(body) - used,
                                     "%s{\"core\":%d,\"load\":%s}",
                                     core == 0 ? "" : ",", core, load);
        if (written <= 0 || (size_t)written >= sizeof(body) - used) {
            connectionSendError(connection, "500 Internal Server Error", "response_too_large",
                                "The CPU sample does not fit in a response.");
            return;
        }
        used += (size_t)written;
    }
    const int tail = snprintf(body + used, sizeof(body) - used, "]}");
    if (tail <= 0 || (size_t)tail >= sizeof(body) - used) {
        connectionSendError(connection, "500 Internal Server Error", "response_too_large",
                            "The CPU sample does not fit in a response.");
        return;
    }
    connectionSendJson(connection, "200 OK", body, used + (size_t)tail);
}
