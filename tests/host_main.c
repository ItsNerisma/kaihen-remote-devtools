/* Runs the plugin's HTTP server on the PC:
 *   server <port> <folder> [full]
 * The folder plays the SD card. Plugins are simulated and start with
 * "overlay" active. SIGTERM plays the part of kaiHEN's exit request. */
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "encode_jpeg.h"
#include "platform.h"
#include "server.h"

#define OWN_PROCESS_ID 100
#define FREE_SPACE_BYTES (64ull * 1024 * 1024)

// Read by the video's threads too.
static atomic_int g_exit;
static int g_restarting;
static bool g_full;
static const char* g_root;
static int g_file = -1;

static void requestExit(int signal_number) {
    (void)signal_number;
    g_exit = 1;
}

uint64_t platformNowMs(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

void platformSleepMs(uint32_t duration_ms) {
    usleep(duration_ms * 1000u);
}

bool platformExitRequested(void) {
    return g_exit != 0;
}

/* ----- Plugins ----- */

typedef struct {
    const char* name;
    PluginState state;
    uint64_t process_id;
} FakePlugin;

/* The name says how the plugin answers an action. */
static FakePlugin g_plugins[] = {
    {"Overlay", PluginState_Active, UINT64_MAX},
    {"kaihen-remote-devtools", PluginState_Active, OWN_PROCESS_ID},
    {"stopped", PluginState_Stopped, 0},
    {"stuck", PluginState_Active, 110},
    {"crashes", PluginState_Stopped, 0},
    {"slow-ready", PluginState_Stopped, 0},
    {"busy", PluginState_Stopped, 0},
    {"liar", PluginState_Active, 120},
};
#define PLUGIN_COUNT (sizeof(g_plugins) / sizeof(g_plugins[0]))

static uint64_t g_next_process_id = 200;
static ActionResult g_result;
static int g_polls_left;

/* The longest inventory: every name byte needs a six-character escape. */
static void fillInventory(Inventory* out) {
    char name[PLUGIN_NAME_SIZE];
    memset(name, 1, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    for (int i = 0; i <= MAX_INSTALLED_PLUGINS; i++) {
        name[0] = (char)(1 + i % 16);
        name[1] = (char)(1 + i / 16);
        const bool added = inventoryAddInstalled(out, name);
        if (added != (i < MAX_INSTALLED_PLUGINS)) {
            abort();
        }
        if (i < MAX_ACTIVE_PLUGINS) {
            inventoryAddActive(out, name, UINT64_MAX);
        }
    }
}

void platformReadInventory(Inventory* out) {
    out->registry_complete = true;
    if (g_full) {
        fillInventory(out);
        return;
    }
    for (size_t i = 0; i < PLUGIN_COUNT; i++) {
        inventoryAddInstalled(out, g_plugins[i].name);
        if (g_plugins[i].state != PluginState_Stopped) {
            inventoryAddActive(out, g_plugins[i].name, g_plugins[i].process_id);
        }
    }
    inventoryAddActive(out, "OVERLAY", 1);
    inventoryAddActive(out, "lost", 0);
    inventoryAddInstalled(out, "quote\"\\\n");
}

static FakePlugin* findPlugin(const char* name) {
    for (size_t i = 0; i < PLUGIN_COUNT; i++) {
        if (pluginNamesEqual(g_plugins[i].name, name)) {
            return &g_plugins[i];
        }
    }
    return NULL;
}

bool platformHenOpen(void) {
    return true;
}

void platformHenClose(void) {
}

bool platformPluginState(const char* name, PluginState* out_state, uint64_t* out_process_id) {
    const FakePlugin* plugin = findPlugin(name);
    *out_state = plugin != NULL ? plugin->state : PluginState_Stopped;
    *out_process_id = plugin != NULL ? plugin->process_id : 0;
    if (pluginNamesEqual(name, "lost")) {
        *out_state = PluginState_Unknown;
    }
    return true;
}

bool platformIsOwnProcess(uint64_t process_id) {
    return process_id == OWN_PROCESS_ID;
}

ActionResult platformBeginAction(const char* name, PluginAction action) {
    /* kaiHEN asks a plugin that restarts itself to exit at once. */
    if (action == PluginAction_Restart && pluginNamesEqual(name, "kaihen-remote-devtools")) {
        g_restarting = 1;
        g_exit = 1;
    }
    FakePlugin* plugin = findPlugin(name);
    if (plugin == NULL) {
        return ActionResult_Failed;
    }
    if (strcmp(plugin->name, "busy") == 0) {
        return ActionResult_Busy;
    }
    g_polls_left = 2;
    g_result = ActionResult_Ok;
    if (strcmp(plugin->name, "stuck") == 0 && action != PluginAction_Kill) {
        plugin->state = PluginState_Closing;
        g_result = ActionResult_StillClosing;
    } else if (strcmp(plugin->name, "crashes") == 0) {
        g_result = ActionResult_Exited;
    } else if (strcmp(plugin->name, "liar") == 0) {
        // Reports success without doing anything.
    } else if (action == PluginAction_Stop || action == PluginAction_Kill) {
        plugin->state = PluginState_Stopped;
        plugin->process_id = 0;
    } else {
        plugin->state = PluginState_Active;
        plugin->process_id = g_next_process_id++;
        if (strcmp(plugin->name, "slow-ready") == 0) {
            g_result = ActionResult_NotReady;
        }
    }
    return ActionResult_Ok;
}

bool platformActionFinished(ActionResult* out_result, const char** out_stage) {
    *out_result = g_result;
    *out_stage = "running the action";
    return g_polls_left-- == 0;
}

/* ----- SD card files ----- */

static const char* hostPath(char out[4096], const char* path) {
    snprintf(out, 4096, "%s%s", g_root, path);
    return out;
}

static FileResult lastResult(bool succeeded) {
    if (succeeded) return FileResult_Ok;
    if (errno == ENOENT) return FileResult_NotFound;
    if (errno == EEXIST) return FileResult_Exists;
    return FileResult_Failed;
}

bool platformSdOpen(void) {
    return access(g_root, F_OK) == 0;
}

void platformSdClose(void) {
}

FileResult platformFindEntry(const char* path, bool* out_is_directory) {
    char buffer[4096];
    struct stat info;
    const bool found = stat(hostPath(buffer, path), &info) == 0;
    *out_is_directory = found && S_ISDIR(info.st_mode);
    return lastResult(found);
}

FileResult platformMakeDirectory(const char* path) {
    char buffer[4096];
    return lastResult(mkdir(hostPath(buffer, path), 0777) == 0);
}

FileResult platformDeleteFile(const char* path) {
    char buffer[4096];
    return lastResult(unlink(hostPath(buffer, path)) == 0);
}

static int removeEntry(const char* path, const struct stat* info, int type, struct FTW* position) {
    (void)info;
    (void)type;
    (void)position;
    // Simulates a file that another program has open.
    if (strstr(path, "locked") != NULL) {
        errno = EBUSY;
        return -1;
    }
    return remove(path);
}

FileResult platformDeleteFolder(const char* path, bool recursive) {
    char buffer[4096];
    hostPath(buffer, path);
    if (recursive) {
        return lastResult(nftw(buffer, removeEntry, 16, FTW_DEPTH | FTW_PHYS) == 0);
    }
    if (rmdir(buffer) == 0) {
        return FileResult_Ok;
    }
    return errno == ENOTEMPTY ? FileResult_NotEmpty : lastResult(false);
}

FileResult platformRenameFile(const char* from, const char* to) {
    char from_buffer[4096];
    char to_buffer[4096];
    // Simulates a card that fails just before the new file takes its place.
    if (strstr(from, "rename-fails.bin.kdt-part") != NULL) {
        return FileResult_Failed;
    }
    // Like the console, refuse an existing target, which rename() replaces.
    if (access(hostPath(to_buffer, to), F_OK) == 0) {
        return FileResult_Exists;
    }
    return lastResult(rename(hostPath(from_buffer, from), to_buffer) == 0);
}

FileResult platformOpenForRead(const char* path, uint64_t* out_size) {
    char buffer[4096];
    if (strstr(path, "locked") != NULL) {
        return FileResult_InUse;
    }
    g_file = open(hostPath(buffer, path), O_RDONLY);
    if (g_file < 0) {
        return lastResult(false);
    }
    *out_size = (uint64_t)lseek(g_file, 0, SEEK_END);
    return FileResult_Ok;
}

FileResult platformCreateFile(const char* path, uint64_t size) {
    char buffer[4096];
    if (size > FREE_SPACE_BYTES) {
        return FileResult_NoSpace;
    }
    g_file = open(hostPath(buffer, path), O_WRONLY | O_CREAT | O_EXCL, 0666);
    return lastResult(g_file >= 0 && ftruncate(g_file, (off_t)size) == 0);
}

FileResult platformReadFile(uint64_t offset, void* out, size_t size) {
    return pread(g_file, out, size, (off_t)offset) == (ssize_t)size ? FileResult_Ok
                                                                    : FileResult_Failed;
}

FileResult platformWriteFile(uint64_t offset, const void* data, size_t size) {
    return pwrite(g_file, data, size, (off_t)offset) == (ssize_t)size ? FileResult_Ok
                                                                      : FileResult_Failed;
}

FileResult platformCloseFile(void) {
    return lastResult(close(g_file) == 0);
}

/* ----- Virtual controller ----- */

static bool g_input_connected;

static void appendInputTrace(const char* line) {
    char path[4096];
    FILE* file = fopen(hostPath(path, "/input-states.txt"), "a");
    if (file == NULL) {
        abort();
    }
    fputs(line, file);
    fclose(file);
}

/* "player-one" on the SD card stands for a controller that leaves no free slot,
 * and "player-one-stays" for one that cannot be turned off. */
InputPlatformResult platformInputEnsureConnected(bool* out_turned_off, char* message,
                                                 size_t message_size) {
    char path[4096];
    *out_turned_off = false;
    if (access(hostPath(path, "/no-input"), F_OK) == 0) {
        snprintf(message, message_size, "Opening the HID debug service failed (0x1)");
        return InputPlatform_Unavailable;
    }
    if (access(hostPath(path, "/player-one-stays"), F_OK) == 0) {
        g_input_connected = false;
        return InputPlatform_Refused;
    }
    if (unlink(hostPath(path, "/player-one")) == 0) {
        g_input_connected = false;
        *out_turned_off = true;
        appendInputTrace("turn off player 1\n");
    }
    if (!g_input_connected) {
        g_input_connected = true;
        appendInputTrace("connect\n");
    }
    return InputPlatform_Ok;
}

InputPlatformResult platformInputApply(uint32_t buttons, uint8_t left, uint8_t right,
                                       char* message, size_t message_size) {
    if (!g_input_connected) {
        snprintf(message, message_size, "The virtual controller is not connected.");
        return InputPlatform_Failed;
    }
    char line[96];
    snprintf(line, sizeof(line), "state %08x %u %u\n", buttons, (unsigned)left, (unsigned)right);
    appendInputTrace(line);
    return InputPlatform_Ok;
}

bool platformInputIsConnected(void) {
    return g_input_connected;
}

bool platformInputDisconnect(void) {
    if (g_input_connected) {
        g_input_connected = false;
        appendInputTrace("disconnect\n");
    }
    return true;
}

/* ----- Application memory ----- */

#define HOST_CODE_BASE 0x10000000ull
#define HOST_CODE_SIZE 0x1000ull
#define HOST_DATA_BASE 0x20000000ull
#define HOST_DATA_SIZE 0x10000ull
#define HOST_HEAP_BASE 0x30000000ull
#define HOST_HEAP_SIZE 0x1000000ull

static bool hostMemoryRegion(uint64_t address, MemoryRegionInfo* out) {
    if (address >= HOST_CODE_BASE && address - HOST_CODE_BASE < HOST_CODE_SIZE) {
        *out = (MemoryRegionInfo){HOST_CODE_BASE, HOST_CODE_SIZE, 3, 5, true};
        return true;
    }
    if (address >= HOST_DATA_BASE && address - HOST_DATA_BASE < HOST_DATA_SIZE) {
        *out = (MemoryRegionInfo){HOST_DATA_BASE, HOST_DATA_SIZE, 4, 3, true};
        return true;
    }
    if (address >= HOST_HEAP_BASE && address - HOST_HEAP_BASE < HOST_HEAP_SIZE) {
        *out = (MemoryRegionInfo){HOST_HEAP_BASE, HOST_HEAP_SIZE, 5, 3, false};
        return true;
    }
    return false;
}

static MemoryResult hostMemorySpecial(char* message, size_t message_size) {
    char path[4096];
    if (access(hostPath(path, "/memory-no-application"), F_OK) == 0) {
        return MemoryResult_NoApplication;
    }
    if (access(hostPath(path, "/memory-unavailable"), F_OK) == 0) {
        snprintf(message, message_size, "Simulated memory service unavailable");
        return MemoryResult_Unavailable;
    }
    return MemoryResult_Ok;
}

MemoryResult platformMemoryInfo(uint64_t address, MemoryRegionInfo* out,
                                char* message, size_t message_size) {
    const MemoryResult special = hostMemorySpecial(message, message_size);
    if (special != MemoryResult_Ok) {
        return special;
    }
    if (!hostMemoryRegion(address, out)) {
        snprintf(message, message_size, "The simulated address is not mapped");
        return MemoryResult_Unmapped;
    }
    return MemoryResult_Ok;
}

MemoryResult platformMemoryRead(uint64_t address, uint64_t size, void* out,
                                char* message, size_t message_size) {
    const MemoryResult special = hostMemorySpecial(message, message_size);
    if (special != MemoryResult_Ok) {
        return special;
    }
    MemoryRegionInfo region;
    if (!hostMemoryRegion(address, &region)) {
        return MemoryResult_Unmapped;
    }
    const uint64_t offset = address - region.base;
    if (size > region.size - offset) {
        snprintf(message, message_size, "The simulated range crosses its region");
        return MemoryResult_Invalid;
    }
    if (!region.readable) {
        return MemoryResult_NotReadable;
    }
    uint8_t* bytes = out;
    size_t filled = 0;
    if (region.base == HOST_DATA_BASE) {
        char path[4096];
        FILE* file = fopen(hostPath(path, "/memory-data.bin"), "rb");
        if (file != NULL) {
            if (fseek(file, (long)offset, SEEK_SET) == 0) {
                filled = fread(bytes, 1, (size_t)size, file);
            }
            fclose(file);
        }
    }
    for (; filled < size; filled++) {
        bytes[filled] = (uint8_t)((address + filled) & 0xff);
    }
    return MemoryResult_Ok;
}

/* ----- Filesystem heap memory ----- */

#define HOST_FS_HEAP_BASE 0x40000000ull
#define HOST_FS_HEAP_SIZE 0x10000ull
#define HOST_FS_CODE_BASE 0x50000000ull
#define HOST_FS_CODE_SIZE 0x1000ull

static bool hostFsMemoryRegion(uint64_t address, MemoryRegionInfo* out) {
    if (address >= HOST_FS_HEAP_BASE && address - HOST_FS_HEAP_BASE < HOST_FS_HEAP_SIZE) {
        *out = (MemoryRegionInfo){HOST_FS_HEAP_BASE, HOST_FS_HEAP_SIZE, 5, 3, true};
        return true;
    }
    if (address >= HOST_FS_CODE_BASE && address - HOST_FS_CODE_BASE < HOST_FS_CODE_SIZE) {
        *out = (MemoryRegionInfo){HOST_FS_CODE_BASE, HOST_FS_CODE_SIZE, 3, 5, false};
        return true;
    }
    return false;
}

static MemoryResult hostFsSpecial(char* message, size_t message_size) {
    char path[4096];
    if (access(hostPath(path, "/fs-heap-unavailable"), F_OK) == 0) {
        snprintf(message, message_size, "Simulated filesystem heap unavailable");
        return MemoryResult_Unavailable;
    }
    return MemoryResult_Ok;
}

MemoryResult platformFsHeapInfo(uint64_t address, MemoryRegionInfo* out,
                                char* message, size_t message_size) {
    const MemoryResult special = hostFsSpecial(message, message_size);
    if (special != MemoryResult_Ok) return special;
    if (!hostFsMemoryRegion(address, out)) {
        return MemoryResult_Unmapped;
    }
    return MemoryResult_Ok;
}

MemoryResult platformFsHeapRead(uint64_t address, uint64_t size, void* out,
                                char* message, size_t message_size) {
    const MemoryResult special = hostFsSpecial(message, message_size);
    if (special != MemoryResult_Ok) return special;
    MemoryRegionInfo region;
    if (!hostFsMemoryRegion(address, &region)) {
        return MemoryResult_Unmapped;
    }
    const uint64_t offset = address - region.base;
    if (size > region.size - offset) {
        snprintf(message, message_size, "The simulated FS range crosses its region");
        return MemoryResult_Invalid;
    }
    if (!region.readable) {
        return MemoryResult_NotReadable;
    }
    uint8_t* bytes = out;
    size_t filled = 0;
    char path[4096];
    FILE* file = fopen(hostPath(path, "/fs-heap-data.bin"), "rb");
    if (file != NULL) {
        if (fseek(file, (long)offset, SEEK_SET) == 0) {
            filled = fread(bytes, 1, (size_t)size, file);
        }
        fclose(file);
    }
    for (; filled < size; filled++) {
        bytes[filled] = (uint8_t)((address + filled) & 0xff);
    }
    return MemoryResult_Ok;
}

/* ----- CPU load ----- */

CpuResult platformCpuSample(CpuSample* out, char* message, size_t message_size) {
    memset(out, 0, sizeof(*out));
    char path[4096];
    if (access(hostPath(path, "/no-cpu"), F_OK) == 0) {
        snprintf(message, message_size, "Simulated CPU sampling unavailable");
        return CpuResult_Unavailable;
    }
    static const float defaults[PLATFORM_CPU_CORES] = {
        0.125f, 0.25f, 0.5f, 0.75f, 0.0f, 1.0f, 0.375f, 0.625f,
    };
    memcpy(out->load, defaults, sizeof(defaults));
    FILE* file = fopen(hostPath(path, "/cpu-loads.txt"), "r");
    if (file != NULL) {
        for (int core = 0; core < PLATFORM_CPU_CORES; core++) {
            float value;
            if (fscanf(file, "%f", &value) != 1) break;
            if (value < 0.0f) value = 0.0f;
            if (value > 1.0f) value = 1.0f;
            out->load[core] = value;
        }
        fclose(file);
    }
    out->available_mask = (1u << PLATFORM_CPU_CORES) - 1u;
    return CpuResult_Ok;
}

/* ----- Screen ----- */

/* Keeps the cards in a file of the simulated SD card, for the tests to read. */
void platformNotify(const char* title, const char* text) {
    char path[4096];
    FILE* file = fopen(hostPath(path, "/notifications.txt"), "a");
    if (file == NULL) {
        abort();
    }
    fprintf(file, "%s: %s\n", title, text);
    fclose(file);
}

// Refuse the second request so the client must not reuse the first image.
bool platformCaptureScreen(void* out, size_t capacity, size_t* out_size,
                           char* message, size_t message_size) {
    static bool captured;
    if (captured) {
        snprintf(message, message_size, "Capturing the screen failed (0x1)");
        return false;
    }
    captured = true;
    memset(out, 0xD8, capacity);
    ((unsigned char*)out)[0] = 0xFF;
    *out_size = capacity;
    return true;
}

/* ----- Video ----- */

/* A still picture, then a moving bar. The third frame is late, and one is too detailed
 * for the plugin's buffer. */
#define LATE_FRAME 2u
#define NOISY_FRAME 6u
static uint8_t g_frames[3][CAPTURE_NV12_BYTES];
static unsigned g_frame;

void platformVideoPrepare(void) {
}

bool platformVideoOpen(char* message, size_t message_size) {
    // Simulates a console that refuses the capture.
    char path[4096];
    if (access(hostPath(path, "/no-video"), F_OK) == 0) {
        snprintf(message, message_size, "Opening gsv:t failed (0x1).");
        return false;
    }
    g_frame = 0;
    return true;
}

void platformVideoClose(void) {
}

bool platformVideoBegin(void) {
    uint8_t* nv12 = g_frames[g_frame % 3];
    if (g_frame == NOISY_FRAME) {
        for (size_t i = 0; i < CAPTURE_NV12_BYTES; i++) {
            nv12[i] = (uint8_t)rand();
        }
        return true;
    }
    memset(nv12, 64, CAPTURE_Y_BYTES);
    memset(nv12 + CAPTURE_Y_BYTES, 128, CAPTURE_NV12_BYTES - CAPTURE_Y_BYTES);
    const unsigned x = g_frame < 4 ? 0 : g_frame * 12 % 1800;
    for (unsigned y = 0; y < CAPTURE_HEIGHT; y++) {
        memset(nv12 + y * CAPTURE_STRIDE_BYTES + x, 202, 120);
    }
    return true;
}

const uint8_t* platformVideoFinish(void) {
    const unsigned n = g_frame++;
    if (n == LATE_FRAME) {
        platformSleepMs(180);
    }
    return g_frames[n % 3];
}

int main(int argc, char** argv) {
    if (argc < 3) {
        return 2;
    }
    g_root = argv[2];
    g_full = argc > 3 && strcmp(argv[3], "full") == 0;
    signal(SIGTERM, requestExit);
    signal(SIGPIPE, SIG_IGN);
    /* A restart runs the server again, as the new process would. */
    do {
        g_exit = 0;
        g_restarting = 0;
        serverRun((uint16_t)atoi(argv[1]));
    } while (g_restarting);
    return 0;
}
