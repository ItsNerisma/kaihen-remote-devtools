#include "actions.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "platform.h"
#include "sw2log.h"
#include "video.h"

/* kaiHEN waits for a game launch, for the old process and for the new one in
 * turn. cli/src/console.js waits longer than this. */
#define ACTION_DEADLINE_MS 40000
#define ACTION_POLL_MS 100
#define ANSWER_DEADLINE_MS 2000

static bool parseAction(const char* text, PluginAction* out) {
    static const char* const names[] = {
        [PluginAction_Start] = "start",
        [PluginAction_Stop] = "stop",
        [PluginAction_Restart] = "restart",
        [PluginAction_Kill] = "kill",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(text, names[i]) == 0) {
            *out = (PluginAction)i;
            return true;
        }
    }
    return false;
}

static bool isValidName(const char* name) {
    return name[0] != '\0' && name[0] != '.' && strpbrk(name, "/\\:") == NULL;
}

static bool isInstalled(const char* name) {
    static Inventory inventory;
    memset(&inventory, 0, sizeof(inventory));
    platformReadInventory(&inventory);
    for (size_t i = 0; i < inventory.installed_count; i++) {
        if (pluginNamesEqual(inventory.installed[i], name)) {
            return true;
        }
    }
    return false;
}

static void sendState(Connection* connection, bool already, PluginState state,
                      uint64_t process_id, bool ready) {
    char pid[24] = "null";
    if (state == PluginState_Active) {
        snprintf(pid, sizeof(pid), "\"%" PRIu64 "\"", process_id);
    }
    char body[128];
    const int size = snprintf(body, sizeof(body),
                              "{\"already\":%s,\"active\":%s,\"pid\":%s,\"ready\":%s}",
                              already ? "true" : "false",
                              state == PluginState_Active ? "true" : "false", pid,
                              ready ? "true" : "false");
    connectionSendJson(connection, "200 OK", body, (size_t)size);
}

static void sendActionError(Connection* connection, ActionResult result, const char* stage) {
    char message[160];
    switch (result) {
    case ActionResult_Busy:
        connectionSendError(connection, "409 Conflict", "busy",
                            "kaiHEN is busy with another plugin action or a game launch.");
        return;
    case ActionResult_StillClosing:
        connectionSendError(connection, "409 Conflict", "still_running",
                            "The plugin was asked to close and still runs after 5 seconds. "
                            "Try again to wait longer, or use kill.");
        return;
    case ActionResult_BadFile:
        connectionSendError(connection, "422 Unprocessable Content", "bad_plugin_file",
                            "The NSO on the SD card is not complete. Nothing was stopped.");
        return;
    case ActionResult_Exited:
        connectionSendError(connection, "500 Internal Server Error", "plugin_exited",
                            "The plugin started, then exited before it was ready.");
        return;
    case ActionResult_Unsupported:
        connectionSendError(connection, "501 Not Implemented", "feature_unavailable",
                            "This kaiHEN build cannot start or stop plugins.");
        return;
    default:
        snprintf(message, sizeof(message), "kaiHEN failed while %s.", stage);
        connectionSendError(connection, "500 Internal Server Error", "action_failed", message);
    }
}

static void sendUnknownResult(Connection* connection, const char* message) {
    connectionSendError(connection, "504 Gateway Timeout", "unknown_result", message);
}

static bool waitForAction(ActionResult* out_result, const char** out_stage) {
    const uint64_t deadline_ms = platformNowMs() + ACTION_DEADLINE_MS;
    while (!platformActionFinished(out_result, out_stage)) {
        if (platformExitRequested() || platformNowMs() >= deadline_ms) {
            return false;
        }
        platformSleepMs(ACTION_POLL_MS);
    }
    return true;
}

/* Answers without an action when the state already settles the request. */
static bool settleFromState(Connection* connection, const char* name, PluginAction action,
                            PluginState state, uint64_t process_id) {
    if (state == PluginState_Unknown) {
        connectionSendError(connection, "409 Conflict", "unknown_state",
                            "kaiHEN cannot tell which process is this plugin. Restart the console.");
        return true;
    }
    if (state == PluginState_Stopped) {
        if (!isInstalled(name)) {
            connectionSendError(connection, "404 Not Found", "unknown_plugin",
                                "No plugin with this name is running or on the SD card.");
            return true;
        }
        if (action == PluginAction_Stop || action == PluginAction_Kill) {
            sendState(connection, true, state, 0, true);
            return true;
        }
        return false;
    }
    if (action == PluginAction_Start) {
        if (state == PluginState_Closing) {
            sendActionError(connection, ActionResult_StillClosing, "");
        } else {
            sendState(connection, true, state, process_id, true);
        }
        return true;
    }
    /* Restarting itself works: kaiHEN starts the new process. Stopping would
     * leave nothing to start it again. */
    if (action != PluginAction_Restart && platformIsOwnProcess(process_id)) {
        connectionSendError(connection, "403 Forbidden", "self_protected",
                            "This plugin serves the request and cannot stop itself.");
        return true;
    }
    return false;
}

/* kaiHEN asks this process to exit, so the answer cannot wait for the result.
 * The client watches for the new PID instead. */
static void sendRestarting(Connection* connection, uint64_t process_id) {
    char body[64];
    const int size = snprintf(body, sizeof(body), "{\"restarting\":true,\"pid\":\"%" PRIu64 "\"}",
                              process_id);
    connectionSendJson(connection, "200 OK", body, (size_t)size);
}

static void notifyChange(const char* name, PluginAction action, PluginState previous_state) {
    if (videoIsRecording()) {
        return;
    }
    const char* change = "started";
    if (action == PluginAction_Stop) {
        change = "stopped";
    } else if (action == PluginAction_Kill) {
        change = "killed";
    } else if (previous_state != PluginState_Stopped) {
        change = "restarted";
    }
    char text[PLUGIN_NAME_SIZE + 16];
    snprintf(text, sizeof(text), "**%s** %s", name, change);
    platformNotify("khtools", text);
}

static void runAction(Connection* connection, const char* name, PluginAction action) {
    PluginState state;
    uint64_t previous_id = 0;
    if (!platformPluginState(name, &state, &previous_id)) {
        sendActionError(connection, ActionResult_Failed, "reading the plugin state");
        return;
    }
    if (settleFromState(connection, name, action, state, previous_id)) {
        return;
    }
    const PluginState previous_state = state;

    const char* stage = "accepting the action";
    ActionResult result = platformBeginAction(name, action);
    if (result == ActionResult_Ok && platformIsOwnProcess(previous_id)) {
        logLine("actions: %s restarts itself", name);
        /* Reading kaiHEN's inventory may have used up the request's time. */
        connectionExtendDeadline(connection, ANSWER_DEADLINE_MS);
        /* The exit request can arrive before the answer is sent. The deadline
         * stays well within the five seconds that kaiHEN waits. */
        connection->outlives_exit = true;
        sendRestarting(connection, previous_id);
        return;
    }
    if (result == ActionResult_Ok && !waitForAction(&result, &stage)) {
        connectionExtendDeadline(connection, ANSWER_DEADLINE_MS);
        sendUnknownResult(connection, "kaiHEN has not finished. The action may still take effect.");
        return;
    }
    logLine("actions: %s action=%d result=%d", name, (int)action, (int)result);
    connectionExtendDeadline(connection, ANSWER_DEADLINE_MS);
    if (result != ActionResult_Ok && result != ActionResult_NotReady) {
        sendActionError(connection, result, stage);
        return;
    }

    /* kaiHEN's status does not name the plugin it describes, and another program
     * may have started an action since. Only the process itself is proof. */
    uint64_t process_id = 0;
    const bool should_run = action == PluginAction_Start || action == PluginAction_Restart;
    if (!platformPluginState(name, &state, &process_id) ||
        state != (should_run ? PluginState_Active : PluginState_Stopped) ||
        (should_run && process_id == previous_id)) {
        sendUnknownResult(connection, "kaiHEN reported success, but the plugin is not in the expected state.");
        return;
    }
    notifyChange(name, action, previous_state);
    sendState(connection, false, state, process_id, result == ActionResult_Ok);
}

void actionsRun(Connection* connection, const HttpRequest* request) {
    char name[PLUGIN_NAME_SIZE];
    char action_text[16];
    PluginAction action;
    if (!httpQueryGet(request->query, "action", action_text, sizeof(action_text)) ||
        !parseAction(action_text, &action)) {
        connectionSendError(connection, "400 Bad Request", "invalid_request", "Unknown action.");
        return;
    }
    if (!httpQueryGet(request->query, "name", name, sizeof(name)) || !isValidName(name)) {
        connectionSendError(connection, "404 Not Found", "unknown_plugin",
                            "This is not a plugin name.");
        return;
    }
    if (!platformHenOpen()) {
        connectionSendError(connection, "503 Service Unavailable", "hen_unavailable",
                            "The plugin cannot connect to kaiHEN.");
        return;
    }
    runAction(connection, name, action);
    platformHenClose();
}
