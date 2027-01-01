#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "inventory.h"

/* What the HTTP server needs from its host. platform_nx.c implements it on the
 * console and tests/host_main.c on the PC. */

/* Milliseconds from an arbitrary start; never goes backwards. */
uint64_t platformNowMs(void);
void platformSleepMs(uint32_t duration_ms);
bool platformExitRequested(void);
void platformReadInventory(Inventory* out);

/* ----- SD card files -----
 * Call between platformSdOpen and platformSdClose. Paths are absolute from the
 * SD card's root and shorter than PLATFORM_PATH_SIZE. One file is open at a
 * time. */

#define PLATFORM_PATH_SIZE 0x301

typedef enum {
    FileResult_Ok,
    FileResult_NotFound,
    FileResult_Exists,
    /* Another program has the file open. */
    FileResult_InUse,
    FileResult_NoSpace,
    FileResult_NotEmpty,
    FileResult_Failed,
} FileResult;

bool platformSdOpen(void);
void platformSdClose(void);
FileResult platformFindEntry(const char* path, bool* out_is_directory);
FileResult platformMakeDirectory(const char* path);
FileResult platformDeleteFile(const char* path);
/* Without recursive, fails with FileResult_NotEmpty unless the folder is empty.
 * With it, a failure can leave part of the content deleted. */
FileResult platformDeleteFolder(const char* path, bool recursive);
/* Fails when the target exists. */
FileResult platformRenameFile(const char* from, const char* to);

FileResult platformOpenForRead(const char* path, uint64_t* out_size);
/* Creates a file and reserves its final size. */
FileResult platformCreateFile(const char* path, uint64_t size);
/* Read and write exactly size bytes, or fail. */
FileResult platformReadFile(uint64_t offset, void* out, size_t size);
FileResult platformWriteFile(uint64_t offset, const void* data, size_t size);
/* Reports whether everything written reached the SD card. */
FileResult platformCloseFile(void);

/* ----- Plugin actions ----- */

typedef enum {
    PluginAction_Start,
    PluginAction_Stop,
    PluginAction_Restart,
    PluginAction_Kill,
} PluginAction;

typedef enum {
    PluginState_Stopped,
    PluginState_Active,
    PluginState_Closing,
    /* kaiHEN cannot tell which process is this plugin's. */
    PluginState_Unknown,
} PluginState;

typedef enum {
    ActionResult_Ok,
    /* The plugin runs, but did not report that it was ready. */
    ActionResult_NotReady,
    ActionResult_Busy,
    ActionResult_StillClosing,
    ActionResult_BadFile,
    ActionResult_Exited,
    ActionResult_Unsupported,
    ActionResult_Failed,
} ActionResult;

/* Call between platformHenOpen and platformHenClose. */
bool platformHenOpen(void);
void platformHenClose(void);
/* out_process_id is zero unless the plugin is active or closing. */
bool platformPluginState(const char* name, PluginState* out_state, uint64_t* out_process_id);
bool platformIsOwnProcess(uint64_t process_id);
/* Asks kaiHEN to begin. Ok means accepted, not done. */
ActionResult platformBeginAction(const char* name, PluginAction action);
/* Returns false while the action continues. stage names the step reached. */
bool platformActionFinished(ActionResult* out_result, const char** out_stage);

/* ----- Application memory -----
 * These calls read the running application known to RO, one request at a time.
 * Heap and other non-code/data regions are reported by Info but cannot be read. */

typedef enum {
    MemoryResult_Ok,
    MemoryResult_NoApplication,
    MemoryResult_Unavailable,
    MemoryResult_Unmapped,
    MemoryResult_NotReadable,
    MemoryResult_Invalid,
    MemoryResult_Failed,
} MemoryResult;

typedef struct {
    uint64_t base;
    uint64_t size;
    uint32_t type;
    /* Bit 0 read, bit 1 write, bit 2 execute. */
    uint32_t permissions;
    bool readable;
} MemoryRegionInfo;

MemoryResult platformMemoryInfo(uint64_t address, MemoryRegionInfo* out,
                                char* message, size_t message_size);
MemoryResult platformMemoryRead(uint64_t address, uint64_t size, void* out,
                                char* message, size_t message_size);

/* The FS process's heap through kaiHEN's private RO commands. Only heap blocks
 * with RW permissions and no attributes are readable. */
MemoryResult platformFsHeapInfo(uint64_t address, MemoryRegionInfo* out,
                                char* message, size_t message_size);
MemoryResult platformFsHeapRead(uint64_t address, uint64_t size, void* out,
                                char* message, size_t message_size);

/* ----- CPU load -----
 * A sample measures the cores that kaiHEN's plugin policy allows. A core
 * without a usable measurement stays clear in available_mask. */

#define PLATFORM_CPU_CORES 8

typedef enum {
    CpuResult_Ok,
    CpuResult_Unavailable,
    CpuResult_Failed,
} CpuResult;

typedef struct {
    uint32_t available_mask;
    float load[PLATFORM_CPU_CORES];
} CpuSample;

CpuResult platformCpuSample(CpuSample* out, char* message, size_t message_size);

/* ----- Screen ----- */

/* Shows a short card above the game or the HOME menu, without waiting for it. A
 * failure is only logged. Copies both texts. The second one can have **bold** and
 * *italic* words. Do not call it during a video, which uses the same
 * memory. */
void platformNotify(const char* title, const char* text);

/* Returns a fresh JPEG in memory without accessing the Album. On failure,
 * message says why and needs no JSON escaping. */
bool platformCaptureScreen(void* out, size_t capacity, size_t* out_size,
                           char* message, size_t message_size);

/* ----- Controller input -----
 * Input goes to the Joy-Con 2 attached to the console, or else to a virtual Pro
 * Controller that stays connected across commands until Disconnect releases it.
 * Errors are logged by the implementation; message is safe to put in JSON. */

typedef enum {
    InputPlatform_Ok,
    InputPlatform_Unavailable,
    InputPlatform_Refused, /* the application has no free player slot */
    InputPlatform_Failed,
} InputPlatformResult;

/* Chooses the controller again for each call. If the application refuses the
 * virtual one, turns off player 1's controllers and tries again. *out_turned_off
 * tells whether any was turned off, even when the result is an error. */
InputPlatformResult platformInputEnsureConnected(bool* out_turned_off, char* message,
                                                 size_t message_size);
InputPlatformResult platformInputApply(uint32_t buttons, uint8_t left, uint8_t right,
                                       char* message, size_t message_size);
bool platformInputIsConnected(void);
bool platformInputDisconnect(void);

/* ----- Video -----
 * Prepare runs on the server's thread. The rest runs on the video's thread, with one
 * capture at a time. */

/* Ends the cards, which use the memory that a capture needs. */
void platformVideoPrepare(void);
/* On failure, message says why and needs no JSON escaping, and Close must not be called. */
bool platformVideoOpen(char* message, size_t message_size);
void platformVideoClose(void);
/* Asks for a frame. After a success, call Finish exactly once. */
bool platformVideoBegin(void);
/* Returns the NV12 frame, laid out as encode_jpeg.h says, or NULL. The last two frames
 * stay readable until the next Finish. */
const uint8_t* platformVideoFinish(void);
