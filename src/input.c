#include "input.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "platform.h"
#include "sw2log.h"

#define INPUT_RECEIVE_IDLE_MS 10000
#define INPUT_RESPONSE_EXTRA_MS 5000
#define INPUT_TICK_MS 10

typedef struct {
    uint32_t buttons;
    uint8_t left;
    uint8_t right;
    uint32_t duration_ms;
} InputRecord;

static _Alignas(4096) uint8_t g_input_body[INPUT_MAX_BODY_BYTES];

static uint32_t readU32(const uint8_t* bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static void decodeRecord(const uint8_t* bytes, InputRecord* out) {
    out->buttons = readU32(bytes);
    out->left = bytes[4];
    out->right = bytes[5];
    out->duration_ms = readU32(bytes + 8);
}

typedef enum {
    BodyResult_Ok,
    BodyResult_Empty,
    BodyResult_TooLarge,
    BodyResult_BadLength,
    BodyResult_Invalid,
} BodyResult;

static bool validRecord(const InputRecord* record) {
    return (record->buttons & ~INPUT_BUTTON_ALL) == 0 && record->left <= INPUT_STICK_MAX &&
           record->right <= INPUT_STICK_MAX &&
           record->duration_ms >= 1 && record->duration_ms <= INPUT_MAX_DURATION_MS;
}

static BodyResult validateBody(const uint8_t* body, size_t size, uint32_t* out_total_ms) {
    if (size == 0) {
        return BodyResult_Empty;
    }
    if (size % INPUT_STATE_BYTES != 0 || size > INPUT_MAX_BODY_BYTES) {
        return BodyResult_BadLength;
    }
    uint64_t total_ms = 0;
    for (size_t offset = 0; offset < size; offset += INPUT_STATE_BYTES) {
        if (body[offset + 6] != 0 || body[offset + 7] != 0) {
            return BodyResult_Invalid;
        }
        InputRecord record;
        decodeRecord(body + offset, &record);
        if (!validRecord(&record)) {
            return BodyResult_Invalid;
        }
        total_ms += record.duration_ms;
        if (total_ms > INPUT_MAX_DURATION_MS) {
            return BodyResult_Invalid;
        }
    }
    *out_total_ms = (uint32_t)total_ms;
    return BodyResult_Ok;
}

static void sendBodyError(Connection* connection, BodyResult result) {
    switch (result) {
    case BodyResult_Empty:
        connectionSendError(connection, "400 Bad Request", "input_invalid_sequence",
                            "The input sequence is empty.");
        return;
    case BodyResult_TooLarge:
        connectionSendError(connection, "413 Payload Too Large", "input_too_large",
                            "The input sequence is too large.");
        return;
    case BodyResult_BadLength:
        connectionSendError(connection, "400 Bad Request", "input_invalid_sequence",
                            "The input sequence has an invalid length.");
        return;
    default:
        connectionSendError(connection, "422 Unprocessable Content", "input_invalid_sequence",
                            "The input sequence contains an invalid state or duration.");
        return;
    }
}

/* Reads exactly content_length bytes. The header checks happen before the
 * client is invited to send the body, so a bad request is refused early. */
static BodyResult receiveBody(Connection* connection, const HttpRequest* request,
                              size_t* out_size) {
    if (!request->has_content_length || request->content_length == 0) {
        return BodyResult_Empty;
    }
    if (request->content_length > INPUT_MAX_BODY_BYTES) {
        return BodyResult_TooLarge;
    }
    if (request->content_length % INPUT_STATE_BYTES != 0) {
        return BodyResult_BadLength;
    }
    static const char go_ahead[] = "HTTP/1.1 100 Continue\r\n\r\n";
    if (request->expects_continue) {
        connectionExtendDeadline(connection, INPUT_RECEIVE_IDLE_MS);
        if (!connectionSend(connection, go_ahead, sizeof(go_ahead) - 1)) {
            return BodyResult_Invalid;
        }
    }
    const size_t size = (size_t)request->content_length;
    size_t filled = 0;
    while (filled < size) {
        connectionExtendDeadline(connection, INPUT_RECEIVE_IDLE_MS);
        const size_t count = connectionReceive(connection, g_input_body + filled, size - filled);
        if (count == 0) {
            return BodyResult_Invalid;
        }
        filled += count;
    }
    *out_size = size;
    return BodyResult_Ok;
}

static void sendPlatformError(Connection* connection, const char* code, const char* message) {
    connectionSendError(connection, "500 Internal Server Error", code, message);
}

static void applyNeutral(void) {
    char message[128];
    if (platformInputApply(0, INPUT_STICK_NONE, INPUT_STICK_NONE, message, sizeof(message)) !=
        InputPlatform_Ok) {
        logLine("input: neutral state failed: %s", message);
    }
}

static bool waitUntil(uint64_t deadline_ms) {
    while (platformNowMs() < deadline_ms) {
        if (platformExitRequested()) {
            return false;
        }
        const uint64_t now = platformNowMs();
        if (now >= deadline_ms) {
            break;
        }
        const uint64_t remaining = deadline_ms - now;
        platformSleepMs(remaining > INPUT_TICK_MS ? INPUT_TICK_MS : (uint32_t)remaining);
    }
    return !platformExitRequested();
}

static void runSequence(Connection* connection, size_t size, uint32_t total_ms) {
    char message[128];
    bool turned_off = false;
    const InputPlatformResult connect_result =
        platformInputEnsureConnected(&turned_off, message, sizeof(message));
    if (connect_result == InputPlatform_Unavailable) {
        connectionSendError(connection, "503 Service Unavailable", "input_unavailable",
                            "Virtual controller unavailable on this console.");
        return;
    }
    if (connect_result == InputPlatform_Refused) {
        logLine("input: no free player slot turned_off=%d", turned_off ? 1 : 0);
        connectionSendError(connection, "409 Conflict", "input_refused",
                            turned_off
                                ? "The application refused the virtual controller, even after "
                                  "player 1's controller was turned off."
                                : "The application refused the virtual controller, and player 1's "
                                  "controller could not be turned off. Turn it off, then try again.");
        return;
    }
    if (connect_result != InputPlatform_Ok) {
        logLine("input: connect failed: %s", message);
        sendPlatformError(connection, "input_connect_failed", message);
        return;
    }

    connectionExtendDeadline(connection, total_ms + INPUT_RESPONSE_EXTRA_MS);
    const uint64_t start_ms = platformNowMs();
    uint64_t planned_ms = 0;
    InputPlatformResult apply_result = InputPlatform_Ok;
    bool interrupted = false;

    for (size_t offset = 0; offset < size; offset += INPUT_STATE_BYTES) {
        InputRecord record;
        decodeRecord(g_input_body + offset, &record);
        apply_result =
            platformInputApply(record.buttons, record.left, record.right, message, sizeof(message));
        if (apply_result != InputPlatform_Ok) {
            break;
        }
        planned_ms += record.duration_ms;
        const uint64_t deadline_ms = start_ms + planned_ms;
        if (!waitUntil(deadline_ms)) {
            interrupted = true;
            break;
        }
    }

    if (interrupted) {
        logLine("input: interrupted after %" PRIu64 " ms", planned_ms);
        applyNeutral();
        if (!platformInputDisconnect()) {
            logLine("input: disconnect failed after interruption");
        }
        connectionSendError(connection, "503 Service Unavailable", "input_interrupted",
                            "The input sequence was interrupted.");
        return;
    }
    if (apply_result != InputPlatform_Ok) {
        logLine("input: apply failed: %s", message);
        applyNeutral();
        if (!platformInputDisconnect()) {
            logLine("input: disconnect failed after apply error");
        }
        sendPlatformError(connection, "input_apply_failed", message);
        return;
    }

    const InputPlatformResult neutral_result =
        platformInputApply(0, INPUT_STICK_NONE, INPUT_STICK_NONE, message, sizeof(message));
    if (neutral_result != InputPlatform_Ok) {
        logLine("input: final neutral state failed: %s", message);
        if (!platformInputDisconnect()) {
            logLine("input: disconnect failed after neutral error");
        }
        sendPlatformError(connection, "input_cleanup_failed", message);
        return;
    }

    const uint64_t elapsed_ms = platformNowMs() - start_ms;
    char body[200];
    const int length = snprintf(body, sizeof(body),
                                "{\"ok\":true,\"steps\":%zu,\"durationMs\":%u,"
                                "\"elapsedMs\":%" PRIu64 ",\"connected\":true,"
                                "\"controllerTurnedOff\":%s}",
                                size / INPUT_STATE_BYTES, (unsigned)total_ms, elapsed_ms,
                                turned_off ? "true" : "false");
    logLine("input: sequence steps=%zu duration_ms=%u elapsed_ms=%" PRIu64,
            size / INPUT_STATE_BYTES, (unsigned)total_ms, elapsed_ms);
    if (length > 0 && (size_t)length < sizeof(body)) {
        connectionSendJson(connection, "200 OK", body, (size_t)length);
    }
}

void inputHandle(Connection* connection, const HttpRequest* request) {
    size_t size = 0;
    const BodyResult received = receiveBody(connection, request, &size);
    if (received != BodyResult_Ok) {
        if (received != BodyResult_Invalid) {
            sendBodyError(connection, received);
        }
        return;
    }
    uint32_t total_ms = 0;
    const BodyResult valid = validateBody(g_input_body, size, &total_ms);
    if (valid != BodyResult_Ok) {
        sendBodyError(connection, valid);
        return;
    }
    runSequence(connection, size, total_ms);
}

void inputDisconnectHandle(Connection* connection, const HttpRequest* request) {
    (void)request;
    if (!platformInputDisconnect()) {
        connectionSendError(connection, "500 Internal Server Error", "input_disconnect_failed",
                            "The virtual controller could not be disconnected cleanly.");
        return;
    }
    static const char body[] = "{\"ok\":true,\"connected\":false}";
    connectionSendJson(connection, "200 OK", body, sizeof(body) - 1);
}

void inputExit(void) {
    if (!platformInputDisconnect()) {
        logLine("input: disconnect during exit failed");
    }
}
