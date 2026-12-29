/* Capture protocol adapted from calbeeb/OunceDVR v1.0.1, stream-module/source/
 * main.c and poc_tipc.h (MIT, see third_party/ouncedvr/LICENSE). libounce adds
 * 16 to TIPC command IDs, so its IDs here differ from the raw wire values. */
#include <switch.h>
#include <switch2/services/gsv.h>
#include <stdio.h>
#include <string.h>

#include "encode_jpeg.h"
#include "notifications_nx.h"
#include "platform.h"
#include "sw2log.h"
#ifdef VI2_PROBE
#include "video_probe.h"
#endif

#define SLOT_COUNT 3u
#define USER_BYTES 0x100000u
#define HEAP_STEP_BYTES 0x200000u
#define EXTRA_BYTES (6 * HEAP_STEP_BYTES)
#define FENCE_TIMEOUT_NS 1000000000ull
#define INVALID_REPLY MAKERESULT(Module_Libnx, LibnxError_BadInput)

static const u64 target_id = 1;
static const u64 stream_name = 0x313d3c617274ull; // "tra<=1"

// GSV3 uses kind 3 for a pitch-linear NV12 capture surface, unlike GSV1.
static const struct {
    u32 reserved;
    u32 kind;
    u16 width_minus_one;
    u16 height_minus_one;
    u8 padding[52];
    u32 count;
} surface_request = {
    .kind = 3, .width_minus_one = CAPTURE_WIDTH - 1,
    .height_minus_one = CAPTURE_HEIGHT - 1, .count = 1,
};
_Static_assert(sizeof(surface_request) == 68, "GSV3 surface request");

typedef struct {
    u8* pixels;
    Handle memory;
    u32 pool;
    u32 image;
} Surface;

typedef struct {
    TipcService root;
    TipcService user;
    GsvSync sync;
    TipcService vi2;
    Handle release_event;
    Handle user_memory;
    Surface surfaces[SLOT_COUNT];
#ifdef VI2_PROBE
    u32 next_slot;
    u64 last_timestamp;
    GsvNativeSync pending;
#endif
    bool target_registered;
    bool streaming;
    u8* extra;
    size_t original_bytes;
    const char* step;
} Capture;

extern char* fake_heap_end;

/* The server serializes requests. Borrow the pages beyond newlib's heap only
 * while capturing, never handing malloc pages still mapped by GSV. */
static Result borrowPages(Capture* c) {
    u64 base;
    Result rc = svcGetInfo(&base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0);
    if (R_FAILED(rc)) {
        return rc;
    }
    const uintptr_t end = (uintptr_t)fake_heap_end;
    if (envHasHeapOverride() || end <= base || (end - base) % HEAP_STEP_BYTES != 0) {
        return INVALID_REPLY;
    }
    MemoryInfo next;
    u32 page;
    rc = svcQueryMemory(&next, &page, end);
    if (R_FAILED(rc) || (next.type & 0xff) != MemType_Unmapped) {
        return R_FAILED(rc) ? rc : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }
    c->original_bytes = end - base;
    void* start;
    rc = svcSetHeapSize(&start, c->original_bytes + EXTRA_BYTES);
    if (R_SUCCEEDED(rc)) {
        c->extra = (u8*)start + c->original_bytes;
    }
    return rc;
}

static Result returnPages(Capture* c) {
    // The last remote reference to transfer memory can outlive session close.
    void* unused;
    Result rc = svcSetHeapSize(&unused, c->original_bytes);
    for (unsigned i = 0; R_FAILED(rc) && i < 20; i++) {
        svcSleepThread(5000000);
        rc = svcSetHeapSize(&unused, c->original_bytes);
    }
    return rc;
}

#define TRY(call) do { Result result_ = (call); if (R_FAILED(result_)) return result_; } while (0)

static Result openGsv(Capture* c) {
    c->step = "Opening gsv:t";
    TRY(smGetServiceOriginal(&c->root.session, smEncodeName("gsv:t")));
    const u32 selector[] = {2, 2, 0};
    u64 cookie;
    c->step = "Opening GSV3";
    TRY(tipcDispatchInOut(&c->root, 1, selector, cookie, .in_send_pid = true,
                          .out_num_objects = 1, .out_objects = &c->user));

    c->step = "Allocating capture pages";
    TRY(borrowPages(c));
    TRY(svcCreateTransferMemory(&c->user_memory, c->extra, USER_BYTES, Perm_None));
    const struct {
        u64 cookie;
        u32 mode;
        u64 flags;
        u8 reserved[24];
        u64 bytes;
    } NX_PACKED init = {cookie, 2, 0x8000000000000007ull, {0}, USER_BYTES};
    c->step = "Initializing GSV3";
    TRY(tipcDispatchIn(&c->user, 2, init, .in_num_handles = 2,
                       .in_handles = {CUR_PROCESS_HANDLE, c->user_memory}));
    TRY(tipcDispatch(&c->user, 11, .in_num_handles = 1, .in_handles = {CUR_PROCESS_HANDLE}));

    // This sync session belongs to our GSV3 user, not libounce's global GSV1.
    c->step = "Opening capture sync";
    TRY(tipcDispatch(&c->user, 202, .out_num_objects = 1, .out_objects = &c->sync.s));
    TRY(tipcDispatchOut(&c->sync.s, 1, c->sync.capacity));
    if (!c->sync.capacity) {
        return INVALID_REPLY;
    }
    const u32 waiters = 1;
    TRY(tipcDispatchIn(&c->sync.s, 21, waiters));
    c->step = "Opening VI2 capture";
    const u32 role = 1;
    return tipcDispatchIn(&c->user, 802, role, .out_num_objects = 1, .out_objects = &c->vi2);
}

static Result createSurface(TipcService* user, Surface* s, size_t bytes) {
    TRY(svcCreateTransferMemory(&s->memory, s->pixels, bytes, Perm_Rw));
    const struct { u32 type; u64 bytes; } NX_PACKED pool = {3, bytes};
    TRY(tipcDispatchInOut(user, 111, pool, s->pool));
    if (!s->pool) {
        return INVALID_REPLY;
    }
    const struct { u32 pool; u64 bytes; u64 offset; } NX_PACKED map = {s->pool, bytes, 0};
    TRY(tipcDispatchIn(user, 113, map, .in_num_handles = 1, .in_handles = {s->memory}));
    const struct { typeof(surface_request) desc; u32 pool; } image = {surface_request, s->pool};
    TRY(tipcDispatchInOut(user, 811, image, s->image));
    return s->image ? 0 : INVALID_REPLY;
}

static Result allocateSurfaces(Capture* c) {
    struct { u64 bytes; u64 alignment; } layout;
    c->step = "Querying 1080p NV12 layout";
    TRY(tipcDispatchInOut(&c->user, 891, surface_request, layout));
    size_t align = layout.alignment < 0x1000 ? 0x1000 : layout.alignment;
    if (layout.bytes < CAPTURE_NV12_BYTES || layout.bytes > EXTRA_BYTES ||
        align > HEAP_STEP_BYTES || (align & (align - 1)) != 0) {
        return INVALID_REPLY;
    }
    const size_t bytes = (layout.bytes + align - 1) & ~(align - 1);
    const uintptr_t first = ((uintptr_t)c->extra + USER_BYTES + align - 1) & ~(align - 1);
    if (first + SLOT_COUNT * bytes > (uintptr_t)c->extra + EXTRA_BYTES) {
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }
    c->step = "Creating NV12 surfaces";
    for (unsigned i = 0; i < SLOT_COUNT; i++) {
        c->surfaces[i].pixels = (u8*)(first + i * bytes);
        TRY(createSurface(&c->user, &c->surfaces[i], bytes));
    }
    return 0;
}

static Result startCapture(Capture* c) {
    TRY(openGsv(c));
    TRY(allocateSurfaces(c));
    c->step = "Registering VI2 target";
    u32 limit;
    TRY(tipcDispatchOut(&c->vi2, 1, limit));
    if (limit < SLOT_COUNT) {
        return INVALID_REPLY;
    }
    TRY(tipcDispatchIn(&c->vi2, 11, limit, .out_handle_attrs = {SfOutHandleAttr_HipcMove},
                       .out_handles = &c->release_event));
    const struct { u64 target; u64 count; u32 slot; } NX_PACKED target = {target_id, SLOT_COUNT, 1};
    TRY(tipcDispatchIn(&c->vi2, 121, target));
    c->target_registered = true;
    c->step = "Registering VI2 stream";
    const struct { u64 name; u32 slot; } NX_PACKED stream = {stream_name, 1};
    TRY(tipcDispatchIn(&c->vi2, 103, stream));
    c->streaming = true;
    return 0;
}

static Result requestFrame(Capture* c, u32 slot, GsvNativeSync* fence) {
    const struct {
        u64 name;
        u32 image;
        u32 slot;
        u64 target;
        u8 reserved[128];
    } request = {stream_name, c->surfaces[slot].image, slot, target_id, {0}};
    c->step = "Requesting a VI2 frame";
    return tipcDispatchInOut(&c->vi2, 116, request, *fence);
}

static Result finishFrame(Capture* c, u32 slot, GsvNativeSync* fence, u64* timestamp) {
    c->step = "Waiting for a VI2 frame";
    TRY(gsvSyncWaitNative(&c->sync, fence, FENCE_TIMEOUT_NS));
    const struct { u64 target; u32 slot; } NX_PACKED key = {target_id, slot};
    struct {
        u64 reserved;
        u64 counter;
        u8 padding[0x5c];
        Result result;
        u8 trailing[0x30];
    } info;
    _Static_assert(sizeof(info) == 0xa0, "VI2 capture frame info");
    c->step = "Reading VI2 frame status";
    TRY(tipcDispatchInOut(&c->vi2, 131, key, info));
    TRY(info.result);
    *timestamp = info.counter;
    return 0;
}

static Result captureFrame(Capture* c, u32 slot, u64* timestamp) {
    GsvNativeSync fence;
    TRY(requestFrame(c, slot, &fence));
    return finishFrame(c, slot, &fence, timestamp);
}

static void keepFailure(Result* first, Result rc) {
    if (R_SUCCEEDED(*first)) {
        *first = rc;
    }
}

static Result closeCapture(Capture* c) {
    Result first = 0;
    if (c->streaming) {
        GsvNativeSync fence;
        Result rc = tipcDispatchInOut(&c->vi2, 112, stream_name, fence);
        if (R_SUCCEEDED(rc)) {
            rc = gsvSyncWaitNative(&c->sync, &fence, FENCE_TIMEOUT_NS);
        }
        keepFailure(&first, rc);
        keepFailure(&first, tipcDispatchIn(&c->vi2, 102, stream_name));
    }
    if (c->target_registered) {
        keepFailure(&first, tipcDispatchIn(&c->vi2, 122, target_id));
    }
    if (c->release_event) {
        keepFailure(&first, svcCloseHandle(c->release_event));
    }
    if (c->vi2.session) {
        tipcClose(&c->vi2);
        for (int i = SLOT_COUNT - 1; i >= 0; i--) {
            if (c->surfaces[i].image) {
                keepFailure(&first, tipcDispatchIn(&c->user, 812, c->surfaces[i].image));
            }
        }
        keepFailure(&first, tipcDispatch(&c->user, 803));
        for (int i = SLOT_COUNT - 1; i >= 0; i--) {
            if (c->surfaces[i].pool) {
                keepFailure(&first, tipcDispatchIn(&c->user, 112, c->surfaces[i].pool));
            }
        }
    }
    if (c->sync.s.session) tipcClose(&c->sync.s);
    if (c->user.session) tipcClose(&c->user);
    if (c->root.session) tipcClose(&c->root);
    for (unsigned i = 0; i < SLOT_COUNT; i++) {
        if (c->surfaces[i].memory) {
            keepFailure(&first, svcCloseHandle(c->surfaces[i].memory));
        }
    }
    if (c->user_memory) {
        keepFailure(&first, svcCloseHandle(c->user_memory));
    }
    if (c->extra) {
        keepFailure(&first, returnPages(c));
    }
    return first;
}

static Result takeScreenshot(Capture* c, void* out, size_t capacity, size_t* size) {
    TRY(startCapture(c));
    // The first frame can predate the request. Never return it as a fallback.
    u64 first, second;
    TRY(captureFrame(c, 0, &first));
    TRY(captureFrame(c, 1, &second));
    c->step = "Checking VI2 frame freshness";
    if (second <= first) {
        logLine("vi2: counters %llu and %llu", (unsigned long long)first, (unsigned long long)second);
        return INVALID_REPLY;
    }
    c->step = "Encoding the JPEG";
    u8* pixels = c->surfaces[1].pixels;
    armDCacheFlush(pixels, CAPTURE_NV12_BYTES);
    *size = encodeScreenshot(pixels, CAPTURE_NV12_BYTES, out, capacity);
    return *size ? 0 : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
}

bool platformCaptureScreen(void* out, size_t capacity, size_t* out_size,
                           char* message, size_t message_size) {
    Capture capture = {0};
    *out_size = 0;
    size_t size = 0;
    notificationsClear();
    const uint64_t start_ms = platformNowMs();
    Result rc = takeScreenshot(&capture, out, capacity, &size);
    const Result cleanup = closeCapture(&capture);
    if (R_SUCCEEDED(rc)) {
        capture.step = "Releasing capture resources";
        rc = cleanup;
    }
    logLine("vi2: %s rc=0x%08x cleanup=0x%08x bytes=%zu time=%llu ms", capture.step,
            (unsigned)rc, (unsigned)cleanup, size, (unsigned long long)(platformNowMs() - start_ms));
    if (R_FAILED(rc)) {
        snprintf(message, message_size, "%s failed (0x%08x).", capture.step, (unsigned)rc);
        return false;
    }
    *out_size = size;
    return true;
}

#ifdef VI2_PROBE
static bool beginVideoFrame(void* source) {
    Capture* c = source;
    Result rc = requestFrame(c, c->next_slot, &c->pending);
    if (R_FAILED(rc)) {
        logLine("video: %s rc=0x%08x slot=%u", c->step, (unsigned)rc, (unsigned)c->next_slot);
    }
    return R_SUCCEEDED(rc);
}

static const uint8_t* finishVideoFrame(void* source) {
    Capture* c = source;
    const u32 slot = c->next_slot;
    u64 timestamp = 0;
    Result rc = finishFrame(c, slot, &c->pending, &timestamp);
    if (R_SUCCEEDED(rc) && timestamp <= c->last_timestamp) {
        c->step = "Non-increasing VI2 timestamp";
        rc = INVALID_REPLY;
    }
    if (R_SUCCEEDED(rc) && R_SUCCEEDED(svcWaitSynchronizationSingle(c->release_event, 0))) {
        // Drain notifications before cycling back to a previously used slot.
        c->step = "Draining VI2 releases";
        u8 bitmap[0x80];
        svcResetSignal(c->release_event);
        rc = tipcDispatch(&c->vi2, 21,
            .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
            .buffers = {{bitmap, sizeof(bitmap)}});
    }
    if (R_FAILED(rc)) {
        logLine("video: %s rc=0x%08x slot=%u", c->step, (unsigned)rc, (unsigned)slot);
        return NULL;
    }
    c->next_slot = (slot + 1) % SLOT_COUNT;
    c->last_timestamp = timestamp;
    u8* pixels = c->surfaces[slot].pixels;
    armDCacheFlush(pixels, CAPTURE_NV12_BYTES);
    return pixels;
}

void sendVideoProbe(Connection* connection, const HttpRequest* request) {
    Capture c = {0};
    Result rc = startCapture(&c);
    if (R_SUCCEEDED(rc)) {
        // Discard the first frame just as for still captures.
        rc = captureFrame(&c, 0, &c.last_timestamp);
        c.next_slot = 1;
    }
    bool complete = false;
    if (R_FAILED(rc)) {
        logLine("video: %s rc=0x%08x", c.step, (unsigned)rc);
        connectionSendError(connection, "503 Service Unavailable", "capture_failed", c.step);
    } else {
        VideoSource source = {&c, beginVideoFrame, finishVideoFrame};
        complete = streamVideo(connection, source, request);
    }
    const Result cleanup = closeCapture(&c);
    logLine("video: complete=%d cleanup=0x%08x", complete, (unsigned)cleanup);
}
#endif
