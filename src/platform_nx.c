#include "platform_nx.h"

#include <kaihen.h>
#include <kaihen/patch.h>
#include <stdio.h>
#include <string.h>

#include "platform.h"
#include "sw2log.h"
#include "worker.h"

/* FS results: module 2. */
#define FS_MODULE 2
#define FS_PATH_NOT_FOUND 1
#define FS_PATH_EXISTS 2
#define FS_FOLDER_NOT_EMPTY 8
#define FS_TARGET_LOCKED 7
#define FS_NO_SPACE_FIRST 30
#define FS_NO_SPACE_LAST 45

#define PLUGINS_FOLDER "/kaihen/plugins"

_Static_assert(PLATFORM_PATH_SIZE == FS_MAX_PATH, "libounce reads whole path buffers");

static FsFileSystem g_sd;
static FsFile g_file;
static bool g_file_written;
static Service g_hen;
static Handle g_exit_event = INVALID_HANDLE;

void platformSetExitEvent(Handle exit_event) {
    g_exit_event = exit_event;
}

uint64_t platformNowMs(void) {
    return armTicksToNs(armGetSystemTick()) / 1000000ull;
}

void platformSleepMs(uint32_t duration_ms) {
    svcSleepThread((s64)duration_ms * 1000000ll);
}

bool platformExitRequested(void) {
    return R_SUCCEEDED(svcWaitSynchronizationSingle(g_exit_event, 0));
}

static void setError(char* out, size_t size, const char* step, Result rc) {
    snprintf(out, size, "%s failed (0x%x)", step, (unsigned)rc);
}

/* Entries that kaiHEN never starts from the plugins folder. LayeredFS is built
 * into HEN, which ignores a separate copy. */
static bool isIgnoredEntry(const char* name) {
    return name[0] == '.' || pluginNamesEqual(name, "__MACOSX") ||
           pluginNamesEqual(name, "layeredfs");
}

static bool isFile(FsFileSystem* sd, const char* path) {
    FsDirEntryType type;
    return R_SUCCEEDED(fsFsGetEntryType(sd, path, &type)) && type == FsDirEntryType_File;
}

/* Finds <name>/<name>.nso and loose <name>.nso files, which HEN moves into a
 * folder when it starts them. */
static Result readInstalled(FsFileSystem* sd, Inventory* out, bool* out_full) {
    // libounce sends FS_MAX_PATH bytes whatever the length of the path.
    static char path[FS_MAX_PATH];
    static FsDirectoryEntry entry;

    memset(path, 0, sizeof(path));
    snprintf(path, sizeof(path), "%s", PLUGINS_FOLDER);
    FsDir directory;
    Result rc = fsFsOpenDirectory(
        sd, path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &directory);
    if (R_FAILED(rc)) {
        return rc;
    }
    for (;;) {
        s64 count = 0;
        rc = fsDirRead(&directory, &count, 1, &entry);
        if (R_FAILED(rc) || count != 1) {
            break;
        }
        size_t length = strnlen(entry.name, sizeof(entry.name));
        if (entry.type == FsDirEntryType_File) {
            if (length <= 4 || !pluginNamesEqual(entry.name + length - 4, ".nso")) {
                continue;
            }
            length -= 4;
        }
        if (length >= PLUGIN_NAME_SIZE) {
            continue;
        }
        char name[PLUGIN_NAME_SIZE] = {0};
        memcpy(name, entry.name, length);
        if (isIgnoredEntry(name)) {
            continue;
        }
        if (entry.type == FsDirEntryType_Dir) {
            memset(path, 0, sizeof(path));
            snprintf(path, sizeof(path), "%s/%s/%s.nso", PLUGINS_FOLDER, name, name);
            if (!isFile(sd, path)) {
                continue;
            }
        }
        if (!inventoryAddInstalled(out, name)) {
            *out_full = true;
            break;
        }
    }
    fsDirClose(&directory);
    return rc;
}

static void readSd(Inventory* out) {
    Result rc = fsInitialize();
    if (R_FAILED(rc)) {
        setError(out->sd_error, sizeof(out->sd_error), "Opening the filesystem service", rc);
        return;
    }
    FsFileSystem sd;
    rc = fsOpenSdCardFileSystem(&sd);
    if (R_FAILED(rc)) {
        setError(out->sd_error, sizeof(out->sd_error), "Opening the SD card", rc);
    } else {
        bool full = false;
        rc = readInstalled(&sd, out, &full);
        if (R_FAILED(rc)) {
            setError(out->sd_error, sizeof(out->sd_error), "Reading " PLUGINS_FOLDER, rc);
        } else if (full) {
            snprintf(out->sd_error, sizeof(out->sd_error), "More than %d plugins on the SD card",
                     MAX_INSTALLED_PLUGINS);
        }
        fsFsClose(&sd);
    }
    fsExit();
}

static Result openHen(Service* out) {
    Service ro;
    Result rc = smGetService(&ro, "ldr:ro");
    if (R_FAILED(rc)) {
        return rc;
    }
    rc = kaihenAttachProcess(&ro);
    if (R_SUCCEEDED(rc)) {
        rc = kaihenOpenHomebrewSession(&ro, out);
    }
    serviceClose(&ro);
    return rc;
}

/* Adds the plugin if it runs. A plugin that is closing still runs. */
static Result addIfActive(Service* hen, const HenPluginName* name, Inventory* out) {
    HenPluginProcess process;
    const Result rc = henGetPluginProcess(hen, name, &process);
    if (R_SUCCEEDED(rc) && process.state != HenPluginState_Stopped &&
        !inventoryAddActive(out, name->name, process.process_id)) {
        out->registry_complete = false;
    }
    return rc;
}

static Result readActive(Service* hen, Inventory* out) {
    for (u32 index = 0;; index++) {
        HenPluginName name;
        Result rc = henGetRunningPluginName(hen, index, &name);
        if (rc == MAKERESULT(Module_Libnx, LibnxError_NotFound)) {
            break;
        }
        if (R_SUCCEEDED(rc)) {
            name.name[sizeof(name.name) - 1] = '\0';
            rc = addIfActive(hen, &name, out);
        }
        if (R_FAILED(rc)) {
            return rc;
        }
    }
    /* HEN lists by index, so an exit during the loop can hide a plugin that is
     * still running. Asking for each installed name does not have that gap. */
    for (size_t i = 0; i < out->installed_count; i++) {
        if (inventoryHasActive(out, out->installed[i])) {
            continue;
        }
        HenPluginName name = {0};
        memcpy(name.name, out->installed[i], sizeof(name.name));
        const Result rc = addIfActive(hen, &name, out);
        if (R_FAILED(rc)) {
            return rc;
        }
    }
    return 0;
}

static void readRegistry(Inventory* out) {
    Service hen;
    Result rc = openHen(&hen);
    if (R_FAILED(rc)) {
        setError(out->registry_error, sizeof(out->registry_error), "Connecting to kaiHEN", rc);
        return;
    }
    out->registry_complete = true;
    rc = readActive(&hen, out);
    if (rc == KAIHEN_RESULT_UNKNOWN_COMMAND) {
        snprintf(out->registry_error, sizeof(out->registry_error),
                 "This kaiHEN build cannot list running plugins");
    } else if (R_FAILED(rc)) {
        setError(out->registry_error, sizeof(out->registry_error), "Listing running plugins", rc);
    } else if (out->active_count == MAX_ACTIVE_PLUGINS) {
        // HEN drops the plugins beyond its own limit without saying so.
        out->registry_complete = false;
    }
    serviceClose(&hen);
}

void platformReadInventory(Inventory* out) {
    readSd(out);
    readRegistry(out);
}

/* ----- Application memory ----- */

static bool readableApplicationType(u32 type) {
    switch (type) {
    case MemType_CodeStatic:
    case MemType_CodeMutable:
    case MemType_ModuleCodeStatic:
    case MemType_ModuleCodeMutable:
    case MemType_CodeReadOnly:
    case MemType_CodeWritable:
        return true;
    default:
        return false;
    }
}

/* Opens RO's memory service and finds the running application. The caller
 * owns both handles when this succeeds. */
static MemoryResult openApplicationMemory(Service* out_ro, Handle* out_process,
                                          char* message, size_t message_size) {
    Result rc = pmdmntInitialize();
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Opening the process manager failed (0x%x)", (unsigned)rc);
        return MemoryResult_Unavailable;
    }
    u64 process_id = 0;
    rc = pmdmntGetApplicationProcessId(&process_id);
    pmdmntExit();
    if (R_FAILED(rc) || process_id == 0) {
        return MemoryResult_NoApplication;
    }

    rc = kaihenOpenProcessMemoryService(out_ro);
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Opening application memory failed (0x%x)", (unsigned)rc);
        return MemoryResult_Unavailable;
    }
    rc = kaihenGetApplicationProcess(out_ro, process_id, out_process);
    if (R_FAILED(rc)) {
        serviceClose(out_ro);
        if (rc == MAKERESULT(Module_Libnx, LibnxError_NotFound)) {
            return MemoryResult_NoApplication;
        }
        snprintf(message, message_size, "Finding the application process failed (0x%x)", (unsigned)rc);
        return MemoryResult_Failed;
    }
    return MemoryResult_Ok;
}

MemoryResult platformMemoryInfo(uint64_t address, MemoryRegionInfo* out,
                                char* message, size_t message_size) {
    Service ro;
    Handle process = INVALID_HANDLE;
    MemoryResult result = openApplicationMemory(&ro, &process, message, message_size);
    if (result != MemoryResult_Ok) {
        return result;
    }
    MemoryInfo info = {0};
    const Result rc = kaihenQueryApplicationMemory(&ro, process, address, &info);
    svcCloseHandle(process);
    serviceClose(&ro);
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Querying application memory failed (0x%x)", (unsigned)rc);
        return MemoryResult_Unmapped;
    }
    if (info.type == MemType_Unmapped) {
        return MemoryResult_Unmapped;
    }
    out->base = info.addr;
    out->size = info.size;
    out->type = info.type;
    out->permissions = info.perm;
    out->readable = readableApplicationType(info.type) && (info.perm & Perm_R) != 0;
    return MemoryResult_Ok;
}

MemoryResult platformMemoryRead(uint64_t address, uint64_t size, void* out,
                                char* message, size_t message_size) {
    Service ro;
    Handle process = INVALID_HANDLE;
    MemoryResult result = openApplicationMemory(&ro, &process, message, message_size);
    if (result != MemoryResult_Ok) {
        return result;
    }
    const Result rc = kaihenReadApplicationMemory(&ro, process, address, out, (size_t)size);
    svcCloseHandle(process);
    serviceClose(&ro);
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Reading application memory failed (0x%x)", (unsigned)rc);
        return MemoryResult_Failed;
    }
    return MemoryResult_Ok;
}

/* ----- Filesystem heap memory ----- */

static MemoryResult openFsHeapMemory(Service* out_ro, Handle* out_fs,
                                     char* message, size_t message_size) {
    Service hen;
    Result rc = openHen(&hen);
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Connecting to kaiHEN failed (0x%x)", (unsigned)rc);
        return MemoryResult_Unavailable;
    }
    rc = henGetFilesystemProcess(&hen, out_fs);
    serviceClose(&hen);
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Getting the filesystem process failed (0x%x)", (unsigned)rc);
        return MemoryResult_Unavailable;
    }
    rc = kaihenOpenProcessMemoryService(out_ro);
    if (R_FAILED(rc)) {
        svcCloseHandle(*out_fs);
        snprintf(message, message_size, "Opening FS memory failed (0x%x)", (unsigned)rc);
        return MemoryResult_Unavailable;
    }
    return MemoryResult_Ok;
}

MemoryResult platformFsHeapInfo(uint64_t address, MemoryRegionInfo* out,
                                char* message, size_t message_size) {
    Service ro;
    Handle fs = INVALID_HANDLE;
    MemoryResult result = openFsHeapMemory(&ro, &fs, message, message_size);
    if (result != MemoryResult_Ok) {
        return result;
    }
    MemoryInfo info = {0};
    const Result rc = ouncehenQueryFsMemory(&ro, fs, address, &info);
    svcCloseHandle(fs);
    serviceClose(&ro);
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Querying FS memory failed (0x%x)", (unsigned)rc);
        return MemoryResult_Unmapped;
    }
    if (info.type == MemType_Unmapped) {
        return MemoryResult_Unmapped;
    }
    out->base = info.addr;
    out->size = info.size;
    out->type = info.type;
    out->permissions = info.perm;
    out->readable = info.type == MemType_Heap && info.perm == Perm_Rw && info.attr == 0;
    return MemoryResult_Ok;
}

MemoryResult platformFsHeapRead(uint64_t address, uint64_t size, void* out,
                                char* message, size_t message_size) {
    Service ro;
    Handle fs = INVALID_HANDLE;
    MemoryResult result = openFsHeapMemory(&ro, &fs, message, message_size);
    if (result != MemoryResult_Ok) {
        return result;
    }
    const Result rc = ouncehenReadFsHeap(&ro, fs, address, out, (size_t)size);
    svcCloseHandle(fs);
    serviceClose(&ro);
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Reading FS heap failed (0x%x)", (unsigned)rc);
        return MemoryResult_Failed;
    }
    return MemoryResult_Ok;
}

/* ----- CPU load ----- */

typedef struct {
    s32 core;
    bool ok;
    float load;
} CpuWorkerContext;

static bool readIdleTicks(s32 core, u64* out) {
    for (int attempt = 0; attempt < 20; attempt++) {
        if (R_SUCCEEDED(svcGetInfo(out, InfoType_IdleTickCount, INVALID_HANDLE, (u64)core))) {
            return true;
        }
        platformSleepMs(1);
    }
    return false;
}

static void sampleCpuCore(void* argument) {
    CpuWorkerContext* sample = argument;
    if (R_FAILED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, sample->core, 1u << sample->core))) {
        return;
    }
    u64 idle_before = 0;
    if (!readIdleTicks(sample->core, &idle_before)) {
        return;
    }
    const u64 tick_before = armGetSystemTick();
    platformSleepMs(50);
    u64 idle_after = 0;
    if (!readIdleTicks(sample->core, &idle_after)) {
        return;
    }
    const u64 tick_after = armGetSystemTick();
    if (tick_after <= tick_before || idle_after < idle_before) {
        return;
    }
    const double idle_ratio =
        (double)(idle_after - idle_before) / (double)(tick_after - tick_before);
    double load = 1.0 - idle_ratio;
    if (load < 0.0) load = 0.0;
    if (load > 1.0) load = 1.0;
    sample->load = (float)load;
    sample->ok = true;
}

CpuResult platformCpuSample(CpuSample* out, char* message, size_t message_size) {
    memset(out, 0, sizeof(*out));
    u64 cores = 0;
    Result rc = svcGetInfo(&cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "Reading the allowed CPU cores failed (0x%x)", (unsigned)rc);
        return CpuResult_Failed;
    }
    const u32 mask = (u32)(cores & 0xFF);
    if (mask == 0) {
        snprintf(message, message_size, "This plugin has no CPU core available for sampling");
        return CpuResult_Unavailable;
    }

    CpuWorkerContext contexts[PLATFORM_CPU_CORES] = {0};
    Worker* workers[PLATFORM_CPU_CORES] = {0};
    for (s32 core = 0; core < PLATFORM_CPU_CORES; core++) {
        if ((mask & (1u << core)) == 0) {
            continue;
        }
        contexts[core].core = core;
        workers[core] = workerStart(sampleCpuCore, &contexts[core]);
    }
    for (s32 core = 0; core < PLATFORM_CPU_CORES; core++) {
        if (workers[core] != NULL) {
            workerJoin(workers[core]);
            if (contexts[core].ok) {
                out->available_mask |= 1u << core;
                out->load[core] = contexts[core].load;
            }
        }
    }
    if (out->available_mask == 0) {
        snprintf(message, message_size, "Reading CPU idle ticks failed on every available core");
        return CpuResult_Unavailable;
    }
    return CpuResult_Ok;
}

/* ----- SD card files ----- */

static FileResult fileResult(const char* step, Result rc) {
    if (R_SUCCEEDED(rc)) {
        return FileResult_Ok;
    }
    if (R_MODULE(rc) == FS_MODULE) {
        const u32 description = R_DESCRIPTION(rc);
        if (description == FS_PATH_NOT_FOUND) {
            return FileResult_NotFound;
        }
        if (description == FS_PATH_EXISTS) {
            return FileResult_Exists;
        }
        if (description == FS_FOLDER_NOT_EMPTY) {
            return FileResult_NotEmpty;
        }
        if (description == FS_TARGET_LOCKED) {
            return FileResult_InUse;
        }
        if (description >= FS_NO_SPACE_FIRST && description <= FS_NO_SPACE_LAST) {
            return FileResult_NoSpace;
        }
    }
    logLine("sd: %s rc=0x%08x", step, (unsigned)rc);
    return FileResult_Failed;
}

/* libounce sends FS_MAX_PATH bytes whatever the length of the path. */
static const char* paddedPath(char out[FS_MAX_PATH], const char* path) {
    memset(out, 0, FS_MAX_PATH);
    memcpy(out, path, strnlen(path, FS_MAX_PATH - 1));
    return out;
}

bool platformSdOpen(void) {
    Result rc = fsInitialize();
    if (R_FAILED(rc)) {
        return false;
    }
    rc = fsOpenSdCardFileSystem(&g_sd);
    if (R_FAILED(rc)) {
        fsExit();
        return false;
    }
    return true;
}

void platformSdClose(void) {
    fsFsClose(&g_sd);
    fsExit();
}

FileResult platformFindEntry(const char* path, bool* out_is_directory) {
    char buffer[FS_MAX_PATH];
    FsDirEntryType type;
    const Result rc = fsFsGetEntryType(&g_sd, paddedPath(buffer, path), &type);
    *out_is_directory = R_SUCCEEDED(rc) && type == FsDirEntryType_Dir;
    return fileResult("find", rc);
}

FileResult platformMakeDirectory(const char* path) {
    char buffer[FS_MAX_PATH];
    return fileResult("make folder", fsFsCreateDirectory(&g_sd, paddedPath(buffer, path)));
}

FileResult platformDeleteFile(const char* path) {
    char buffer[FS_MAX_PATH];
    Result rc = fsFsDeleteFile(&g_sd, paddedPath(buffer, path));
    if (R_SUCCEEDED(rc)) {
        rc = fsFsCommit(&g_sd);
    }
    return fileResult("delete", rc);
}

FileResult platformDeleteFolder(const char* path, bool recursive) {
    char buffer[FS_MAX_PATH];
    paddedPath(buffer, path);
    Result rc = recursive ? fsFsDeleteDirectoryRecursively(&g_sd, buffer)
                          : fsFsDeleteDirectory(&g_sd, buffer);
    if (R_SUCCEEDED(rc)) {
        rc = fsFsCommit(&g_sd);
    }
    return fileResult("delete folder", rc);
}

FileResult platformRenameFile(const char* from, const char* to) {
    char from_buffer[FS_MAX_PATH];
    char to_buffer[FS_MAX_PATH];
    Result rc = fsFsRenameFile(&g_sd, paddedPath(from_buffer, from), paddedPath(to_buffer, to));
    if (R_SUCCEEDED(rc)) {
        rc = fsFsCommit(&g_sd);
    }
    return fileResult("rename", rc);
}

static FileResult openFile(const char* path, u32 mode) {
    char buffer[FS_MAX_PATH];
    g_file_written = false;
    return fileResult("open", fsFsOpenFile(&g_sd, paddedPath(buffer, path), mode, &g_file));
}

FileResult platformOpenForRead(const char* path, uint64_t* out_size) {
    FileResult result = openFile(path, FsOpenMode_Read);
    if (result != FileResult_Ok) {
        return result;
    }
    s64 size = 0;
    result = fileResult("get size", fsFileGetSize(&g_file, &size));
    if (result != FileResult_Ok || size < 0) {
        fsFileClose(&g_file);
        return FileResult_Failed;
    }
    *out_size = (uint64_t)size;
    return FileResult_Ok;
}

FileResult platformCreateFile(const char* path, uint64_t size) {
    char buffer[FS_MAX_PATH];
    FileResult result =
        fileResult("create", fsFsCreateFile(&g_sd, paddedPath(buffer, path), (s64)size, 0));
    if (result == FileResult_Ok) {
        result = openFile(path, FsOpenMode_Write);
        if (result != FileResult_Ok) {
            (void)platformDeleteFile(path);
        }
    }
    return result;
}

FileResult platformReadFile(uint64_t offset, void* out, size_t size) {
    u64 count = 0;
    const Result rc = fsFileRead(&g_file, (s64)offset, out, size, FsReadOption_None, &count);
    if (R_SUCCEEDED(rc) && count != size) {
        return FileResult_Failed;
    }
    return fileResult("read", rc);
}

FileResult platformWriteFile(uint64_t offset, const void* data, size_t size) {
    g_file_written = true;
    return fileResult("write",
                      fsFileWrite(&g_file, (s64)offset, data, size, FsWriteOption_None));
}

FileResult platformCloseFile(void) {
    const Result rc = g_file_written ? fsFileFlush(&g_file) : 0;
    fsFileClose(&g_file);
    return fileResult("flush", rc);
}

/* ----- Plugin actions ----- */

bool platformHenOpen(void) {
    return R_SUCCEEDED(openHen(&g_hen));
}

void platformHenClose(void) {
    serviceClose(&g_hen);
}

static HenPluginName henName(const char* name) {
    HenPluginName out = {0};
    memcpy(out.name, name, strnlen(name, sizeof(out.name) - 1));
    return out;
}

bool platformPluginState(const char* name, PluginState* out_state, uint64_t* out_process_id) {
    const HenPluginName hen_name = henName(name);
    HenPluginProcess process;
    if (R_FAILED(henGetPluginProcess(&g_hen, &hen_name, &process))) {
        return false;
    }
    *out_process_id = process.process_id;
    switch (process.state) {
    case HenPluginState_Stopped:
        *out_state = PluginState_Stopped;
        break;
    case HenPluginState_Running:
        *out_state = PluginState_Active;
        break;
    case HenPluginState_Closing:
        *out_state = PluginState_Closing;
        break;
    default:
        *out_state = PluginState_Unknown;
    }
    return true;
}

bool platformIsOwnProcess(uint64_t process_id) {
    u64 own_id = 0;
    // When the ID cannot be read, refusing is the safe answer.
    return R_FAILED(svcGetProcessId(&own_id, CUR_PROCESS_HANDLE)) || own_id == process_id;
}

static ActionResult actionResult(Result rc) {
    switch (rc) {
    case 0:
        return ActionResult_Ok;
    case KAIHEN_RESULT_PLUGIN_BUSY:
        return ActionResult_Busy;
    case KAIHEN_RESULT_PLUGIN_STILL_RUNNING:
        return ActionResult_StillClosing;
    case KAIHEN_RESULT_BAD_PLUGIN_FILE:
        return ActionResult_BadFile;
    case KAIHEN_RESULT_PLUGIN_EXITED:
        return ActionResult_Exited;
    case KAIHEN_RESULT_UNKNOWN_COMMAND:
        return ActionResult_Unsupported;
    default:
        logLine("hen: plugin action rc=0x%08x", (unsigned)rc);
        return ActionResult_Failed;
    }
}

ActionResult platformBeginAction(const char* name, PluginAction action) {
    static const HenPluginAction hen_actions[] = {
        [PluginAction_Start] = HenPluginAction_Start,
        [PluginAction_Stop] = HenPluginAction_Stop,
        [PluginAction_Restart] = HenPluginAction_Restart,
        [PluginAction_Kill] = HenPluginAction_ForceStop,
    };
    const HenPluginName hen_name = henName(name);
    return actionResult(henRunPluginAction(&g_hen, &hen_name, hen_actions[action]));
}

static const char* stageName(u32 stage) {
    switch (stage) {
    case HenPluginStage_OpenProcessManager:
        return "opening the process manager";
    case HenPluginStage_Package:
        return "checking the NSO and writing its package";
    case HenPluginStage_Stop:
        return "stopping the plugin";
    case HenPluginStage_Launch:
    case HenPluginStage_Restore:
    case HenPluginStage_Start:
        return "starting the process";
    case HenPluginStage_Handoff:
    case HenPluginStage_Ready:
        return "waiting for the plugin to be ready";
    default:
        return "running the action";
    }
}

bool platformActionFinished(ActionResult* out_result, const char** out_stage) {
    HenPluginActionStatus status;
    const Result rc = henGetPluginActionStatus(&g_hen, &status);
    if (R_FAILED(rc)) {
        *out_result = actionResult(rc);
        *out_stage = "reading the action status";
        return true;
    }
    if (status.phase != HenPluginActionPhase_Finished) {
        return false;
    }
    *out_result = actionResult(status.result);
    if (*out_result == ActionResult_Ok && status.outcome == HenPluginOutcome_NotReady) {
        *out_result = ActionResult_NotReady;
    }
    *out_stage = stageName(status.stage);
    return true;
}
