/* Displays and records controller input on Switch 2.
 * Press and hold + for 1.5 s to exit. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>

#define PLAYER_COUNT 8
#define EXIT_HOLD_MS 1500
#define LOG_PATH "/switch/input-probe/input-probe.log"

static PadState g_pads[PLAYER_COUNT];
static bool g_previous_connected[PLAYER_COUNT];
static u64 g_previous_buttons[PLAYER_COUNT];
static HidAnalogStickState g_previous_left[PLAYER_COUNT];
static HidAnalogStickState g_previous_right[PLAYER_COUNT];

static FsFileSystem g_sd;
static FsFile g_log;
static bool g_log_open;
static uint64_t g_log_offset;

static uint64_t nowMs(void) {
    return armTicksToNs(armGetSystemTick()) / 1000000ull;
}

static bool openLog(void) {
    memset(&g_sd, 0, sizeof(g_sd));
    memset(&g_log, 0, sizeof(g_log));
    if (R_FAILED(fsOpenSdCardFileSystem(&g_sd))) {
        return false;
    }
    static char path[FS_MAX_PATH];
    memset(path, 0, sizeof(path));
    snprintf(path, sizeof(path), LOG_PATH);
    (void)fsFsDeleteFile(&g_sd, path);
    if (R_FAILED(fsFsCreateFile(&g_sd, path, 0, 0))) {
        fsFsClose(&g_sd);
        return false;
    }
    if (R_FAILED(fsFsOpenFile(&g_sd, path, FsOpenMode_Write, &g_log))) {
        fsFsClose(&g_sd);
        return false;
    }
    g_log_open = true;
    g_log_offset = 0;
    return true;
}

static void writeLog(const char* format, ...) {
    if (!g_log_open) {
        return;
    }
    char line[256];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(line, sizeof(line) - 1, format, args);
    va_end(args);
    if (length <= 0) {
        return;
    }
    if ((size_t)length >= sizeof(line) - 1) {
        length = (int)sizeof(line) - 2;
    }
    line[length++] = '\n';
    const uint64_t end = g_log_offset + (uint64_t)length;
    (void)fsFileSetSize(&g_log, (s64)end);
    const Result rc = fsFileWrite(&g_log, (s64)g_log_offset, line, (u64)length,
                                  FsWriteOption_Flush);
    if (R_SUCCEEDED(rc)) {
        g_log_offset = end;
    }
}

static void closeLog(void) {
    if (!g_log_open) {
        return;
    }
    fsFileClose(&g_log);
    fsFsClose(&g_sd);
    g_log_open = false;
}

static void drawState(uint64_t now) {
    consoleClear();
    printf("\x1b[1;1HInput probe   t=%llu ms\n", (unsigned long long)now);
    printf("Hold + for 1.5 s to exit. Log: %s\n\n", LOG_PATH);
    for (unsigned player = 0; player < PLAYER_COUNT; player++) {
        if (!g_previous_connected[player]) {
            printf("P%u disconnected\n", player + 1);
            continue;
        }
        const HidAnalogStickState left = padGetStickPos(&g_pads[player], 0);
        const HidAnalogStickState right = padGetStickPos(&g_pads[player], 1);
        printf("P%u B=%016llx L=%6d,%6d R=%6d,%6d\n", player + 1,
               (unsigned long long)g_previous_buttons[player], left.x, left.y, right.x, right.y);
    }
    consoleUpdate(NULL);
}

int main(void) {
    consoleInit(NULL);
    padConfigureInput(PLAYER_COUNT, HidNpadStyleSet_NpadStandard);
    for (unsigned player = 0; player < PLAYER_COUNT; player++) {
        padInitializeWithMask(&g_pads[player], 1UL << player);
    }
    const bool log_ready = openLog();
    const uint64_t start = nowMs();
    writeLog("=== start log=%d ===", log_ready ? 1 : 0);

    bool plus_held = false;
    uint64_t plus_start = 0;

    while (appletMainLoop()) {
        const uint64_t now = nowMs() - start;
        bool any_plus = false;

        for (unsigned player = 0; player < PLAYER_COUNT; player++) {
            PadState* pad = &g_pads[player];
            padUpdate(pad);
            const bool connected = padIsConnected(pad);
            if (connected != g_previous_connected[player]) {
                g_previous_connected[player] = connected;
                writeLog("t=%llu P%u connected=%d", (unsigned long long)now, player + 1,
                         connected ? 1 : 0);
                g_previous_buttons[player] = 0;
                g_previous_left[player] = (HidAnalogStickState){0, 0};
                g_previous_right[player] = (HidAnalogStickState){0, 0};
            }
            if (!connected) {
                continue;
            }

            const u64 buttons = padGetButtons(pad);
            const HidAnalogStickState left = padGetStickPos(pad, 0);
            const HidAnalogStickState right = padGetStickPos(pad, 1);
            if (buttons & HidNpadButton_Plus) {
                any_plus = true;
            }
            const bool changed =
                buttons != g_previous_buttons[player] || left.x != g_previous_left[player].x ||
                left.y != g_previous_left[player].y || right.x != g_previous_right[player].x ||
                right.y != g_previous_right[player].y;
            if (changed) {
                const u64 down = buttons & ~g_previous_buttons[player];
                const u64 up = g_previous_buttons[player] & ~buttons;
                writeLog("t=%llu P%u buttons=%016llx down=%016llx up=%016llx "
                         "L=%d,%d R=%d,%d",
                         (unsigned long long)now, player + 1, (unsigned long long)buttons,
                         (unsigned long long)down, (unsigned long long)up, left.x, left.y,
                         right.x, right.y);
            }
            g_previous_buttons[player] = buttons;
            g_previous_left[player] = left;
            g_previous_right[player] = right;
        }

        if (any_plus) {
            if (!plus_held) {
                plus_held = true;
                plus_start = now;
            } else if (now - plus_start >= EXIT_HOLD_MS) {
                break;
            }
        } else {
            plus_held = false;
        }

        drawState(now);
    }

    writeLog("=== stop t=%llu ===", (unsigned long long)(nowMs() - start));
    closeLog();
    consoleExit(NULL);
    return 0;
}
