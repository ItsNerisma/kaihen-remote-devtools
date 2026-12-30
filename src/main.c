#include <switch.h>
#include <kaihen/plugin.h>

#include "notifications_nx.h"
#include "platform.h"
#include "platform_nx.h"
#include "server.h"
#include "sw2log.h"

/* A plugin has no services until HEN hands them over, so libounce's default
 * application setup must not run. */
u32 __nx_applet_type = AppletType_None;
/* Holds the sockets' transfer memory and either one screenshot or two video frames.
 * capture_nx.c needs a multiple of 2 MB. */
size_t __nx_heap_size = 0x600000;

void __appInit(void) {}
void __appExit(void) {}

/* The service exists only so that HEN can ask this plugin to exit: HEN ends a
 * plugin without one immediately. It has no commands of its own. */
static Result rejectCommand(u32 command_id, const void* input, size_t input_size,
                            void* output, size_t* output_size, void* context) {
    (void)command_id;
    (void)input;
    (void)input_size;
    (void)output;
    (void)output_size;
    (void)context;
    return MAKERESULT(Module_Libnx, LibnxError_BadInput);
}

/* libounce's default transfer memory (0x234000) leaves too little of the heap above
 * for a screenshot or a video. */
static const SocketInitConfig g_socket_config = {
    .tcp_tx_buf_size = 0x8000,
    .tcp_rx_buf_size = 0x10000,
    .tcp_tx_buf_max_size = 0x8000,
    .tcp_rx_buf_max_size = 0x10000,
    .udp_tx_buf_size = 0x2400,
    .udp_rx_buf_size = 0xA500,
    .sb_efficiency = 4,
    // A call can wait for the network, and each one holds a session: the server's and the video's.
    .num_bsd_sessions = 3,
    .bsd_service_type = BsdServiceType_System,
};

/* Retries because the network may not be up when plugins start at boot. */
static bool openSockets(void) {
    Result last_rc = 0;
    while (!platformExitRequested()) {
        const Result rc = socketInitialize(&g_socket_config);
        if (R_SUCCEEDED(rc)) {
            return true;
        }
        if (rc != last_rc) {
            logLine("sockets unavailable rc=0x%08x", (unsigned)rc);
            last_rc = rc;
        }
        platformSleepMs(1000);
    }
    return false;
}

static Result runUntilExitRequest(PluginService* service, Handle ready_event) {
    Handle exit_event = INVALID_HANDLE;
    Result rc = pluginServiceAcceptExit(service, &exit_event);
    if (R_FAILED(rc)) {
        return rc;
    }

    // HEN waits five seconds for this event, so SD logging comes after it.
    rc = svcSignalEvent(ready_event);
    if (R_FAILED(rc)) {
        return rc;
    }
    logLine("%s started", logName());

    platformSetExitEvent(exit_event);
    if (openSockets()) {
        serverRun(SERVER_DEFAULT_PORT);
        socketExit();
    }
    notificationsExit();
    logLine("%s exiting", logName());
    return 0;
}

static int pluginMain(void* context) {
    (void)context;
    static PluginService service;
    Handle ready_event = INVALID_HANDLE;
    Handle control_session = INVALID_HANDLE;

    Result rc = pluginRuntimeInitializeWithService(&ready_event, &control_session);
    if (R_FAILED(rc)) {
        return (int)rc;
    }

    rc = pluginServiceStart(&service, control_session, rejectCommand, NULL);
    if (R_SUCCEEDED(rc)) {
        rc = runUntilExitRequest(&service, ready_event);
        const Result stop_rc = pluginServiceStop(&service);
        if (R_SUCCEEDED(rc)) {
            rc = stop_rc;
        }
    }

    // The logger's sessions come from the runtime and must close before it.
    logClose();
    pluginRuntimeExit();
    return (int)rc;
}

int main(void) {
    /* kaiHEN 1.0.0 starts multicore plugins on an 8 KiB main stack. */
    return pluginRunWithStack(pluginMain, NULL, 0);
}
