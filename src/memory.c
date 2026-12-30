#include "memory.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "platform.h"
#include "sw2log.h"

#define MEMORY_ADDRESS_TEXT_SIZE 32
#define MEMORY_SIZE_TEXT_SIZE 32
#define MEMORY_READ_MAX 0x400000
#define MEMORY_CHUNK_BYTES 0x10000

/* A response can be streamed in chunks, so the server needs no large heap
 * allocation while a client reads memory. */
static uint8_t g_chunk[MEMORY_CHUNK_BYTES];

static bool parseU64(const char* text, uint64_t* out) {
    if (text == NULL || *text == '\0') {
        return false;
    }
    uint64_t value = 0;
    int base = 10;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text += 2;
        if (*text == '\0') {
            return false;
        }
    }
    for (; *text != '\0'; text++) {
        int digit;
        if (*text >= '0' && *text <= '9') {
            digit = *text - '0';
        } else if (base == 16 && *text >= 'a' && *text <= 'f') {
            digit = *text - 'a' + 10;
        } else if (base == 16 && *text >= 'A' && *text <= 'F') {
            digit = *text - 'A' + 10;
        } else {
            return false;
        }
        if (digit >= base || value > (UINT64_MAX - (uint64_t)digit) / (uint64_t)base) {
            return false;
        }
        value = value * (uint64_t)base + (uint64_t)digit;
    }
    *out = value;
    return true;
}

static const char* memoryTypeName(uint32_t type) {
    /* Values from MemType_* in libounce's switch/kernel/svc.h. */
    switch (type) {
    case 0: return "Unmapped";
    case 1: return "Io";
    case 2: return "Normal";
    case 3: return "CodeStatic";
    case 4: return "CodeMutable";
    case 5: return "Heap";
    case 6: return "SharedMem";
    case 8: return "ModuleCodeStatic";
    case 9: return "ModuleCodeMutable";
    case 11: return "MappedMemory";
    case 12: return "ThreadLocal";
    case 14: return "TransferMem";
    case 20: return "CodeReadOnly";
    case 21: return "CodeWritable";
    default: return "Unknown";
    }
}

static void formatPermissions(uint32_t permissions, char out[4]) {
    out[0] = (permissions & 1) != 0 ? 'r' : '-';
    out[1] = (permissions & 2) != 0 ? 'w' : '-';
    out[2] = (permissions & 4) != 0 ? 'x' : '-';
    out[3] = '\0';
}

static void sendMemoryError(Connection* connection, MemoryResult result, const char* message) {
    switch (result) {
    case MemoryResult_NoApplication:
        connectionSendError(connection, "503 Service Unavailable", "memory_no_application",
                            "No running application is available for memory access.");
        return;
    case MemoryResult_Unavailable:
        connectionSendError(connection, "503 Service Unavailable", "memory_unavailable",
                            message != NULL && message[0] != '\0'
                                ? message
                                : "Application memory access is unavailable.");
        return;
    case MemoryResult_Unmapped:
        connectionSendError(connection, "422 Unprocessable Content", "memory_unmapped",
                            "The address is not mapped in the running application.");
        return;
    case MemoryResult_NotReadable:
        connectionSendError(connection, "422 Unprocessable Content", "memory_not_readable",
                            "The region is not readable through kaiHEN.");
        return;
    case MemoryResult_Invalid:
        connectionSendError(connection, "400 Bad Request", "memory_invalid",
                            message != NULL && message[0] != '\0'
                                ? message
                                : "The memory range is not valid.");
        return;
    default:
        connectionSendError(connection, "500 Internal Server Error", "memory_failed",
                            message != NULL && message[0] != '\0'
                                ? message
                                : "Reading application memory failed.");
        return;
    }
}

static void sendFsHeapError(Connection* connection, MemoryResult result, const char* message) {
    switch (result) {
    case MemoryResult_Unmapped:
        connectionSendError(connection, "422 Unprocessable Content", "fs_heap_unmapped",
                            "The address is not mapped in the filesystem process.");
        return;
    case MemoryResult_NotReadable:
        connectionSendError(connection, "422 Unprocessable Content", "fs_heap_not_readable",
                            "The region is not a readable FS heap allocation.");
        return;
    case MemoryResult_Invalid:
        connectionSendError(connection, "400 Bad Request", "fs_heap_invalid",
                            message != NULL && message[0] != '\0'
                                ? message
                                : "The FS heap range is not valid.");
        return;
    case MemoryResult_Unavailable:
        connectionSendError(connection, "503 Service Unavailable", "fs_heap_unavailable",
                            message != NULL && message[0] != '\0'
                                ? message
                                : "FS heap access is unavailable.");
        return;
    default:
        connectionSendError(connection, "500 Internal Server Error", "fs_heap_failed",
                            message != NULL && message[0] != '\0'
                                ? message
                                : "Reading FS heap memory failed.");
        return;
    }
}

static bool readAddressParameter(const HttpRequest* request, uint64_t* out) {
    char text[MEMORY_ADDRESS_TEXT_SIZE];
    return httpQueryGet(request->query, "address", text, sizeof(text)) &&
           parseU64(text, out);
}

static bool rangeFitsRegion(const MemoryRegionInfo* region, uint64_t address, uint64_t size) {
    if (region->base > address) {
        return false;
    }
    const uint64_t offset = address - region->base;
    return offset <= region->size && size <= region->size - offset;
}

static void sendMemoryInfoResponse(Connection* connection, uint64_t address,
                                   const MemoryRegionInfo* info) {
    char permissions[4];
    formatPermissions(info->permissions, permissions);
    char body[256];
    const int length = snprintf(
        body, sizeof(body),
        "{\"address\":\"0x%" PRIx64 "\",\"base\":\"0x%" PRIx64
        "\",\"size\":\"%" PRIu64 "\",\"type\":\"%s\",\"permissions\":\"%s\","
        "\"readable\":%s}",
        address, info->base, info->size, memoryTypeName(info->type), permissions,
        info->readable ? "true" : "false");
    if (length <= 0 || (size_t)length >= sizeof(body)) {
        connectionSendError(connection, "500 Internal Server Error", "response_too_large",
                            "The memory information does not fit in a response.");
        return;
    }
    connectionSendJson(connection, "200 OK", body, (size_t)length);
}

typedef MemoryResult (*MemoryReadFn)(uint64_t address, uint64_t size, void* out,
                                     char* message, size_t message_size);

static void streamMemoryRange(Connection* connection, uint64_t address, uint64_t size,
                              MemoryReadFn read, const char* label) {
    connectionExtendDeadline(connection, 30000);
    if (!connectionSendHead(connection, "200 OK", "application/octet-stream", size)) {
        return;
    }
    uint64_t offset = 0;
    while (offset < size) {
        const uint64_t remaining = size - offset;
        const size_t count =
            remaining < MEMORY_CHUNK_BYTES ? (size_t)remaining : MEMORY_CHUNK_BYTES;
        char read_message[128] = {0};
        const MemoryResult result =
            read(address + offset, count, g_chunk, read_message, sizeof(read_message));
        if (result != MemoryResult_Ok) {
            logLine("%s: read at 0x%" PRIx64 " failed: %s", label, address + offset, read_message);
            return;
        }
        if (!connectionSend(connection, g_chunk, count)) {
            return;
        }
        offset += count;
    }
}

void memoryInfoHandle(Connection* connection, const HttpRequest* request) {
    uint64_t address = 0;
    if (!readAddressParameter(request, &address)) {
        connectionSendError(connection, "400 Bad Request", "invalid_request",
                            "The request needs a valid 64-bit address parameter.");
        return;
    }
    MemoryRegionInfo info = {0};
    char message[128] = {0};
    const MemoryResult result =
        platformMemoryInfo(address, &info, message, sizeof(message));
    if (result != MemoryResult_Ok) {
        sendMemoryError(connection, result, message);
        return;
    }
    sendMemoryInfoResponse(connection, address, &info);
}

void memoryReadHandle(Connection* connection, const HttpRequest* request) {
    uint64_t address = 0;
    uint64_t size = 0;
    char size_text[MEMORY_SIZE_TEXT_SIZE];
    if (!readAddressParameter(request, &address) ||
        !httpQueryGet(request->query, "size", size_text, sizeof(size_text)) ||
        !parseU64(size_text, &size)) {
        connectionSendError(connection, "400 Bad Request", "invalid_request",
                            "The request needs valid address and size parameters.");
        return;
    }
    if (size == 0 || size > MEMORY_READ_MAX) {
        connectionSendError(connection, "400 Bad Request", "memory_invalid",
                            "The read size must be between 1 byte and 4 MiB.");
        return;
    }

    MemoryRegionInfo info = {0};
    char message[128] = {0};
    MemoryResult result = platformMemoryInfo(address, &info, message, sizeof(message));
    if (result != MemoryResult_Ok) {
        sendMemoryError(connection, result, message);
        return;
    }
    if (!info.readable) {
        sendMemoryError(connection, MemoryResult_NotReadable, message);
        return;
    }
    if (!rangeFitsRegion(&info, address, size)) {
        connectionSendError(connection, "422 Unprocessable Content", "memory_invalid_range",
                            "The range crosses a memory region boundary.");
        return;
    }

    streamMemoryRange(connection, address, size, platformMemoryRead, "memory");
}

static bool readRangeParameters(Connection* connection, const HttpRequest* request,
                                uint64_t* out_address, uint64_t* out_size) {
    char address_text[MEMORY_ADDRESS_TEXT_SIZE];
    char size_text[MEMORY_SIZE_TEXT_SIZE];
    if (!httpQueryGet(request->query, "address", address_text, sizeof(address_text)) ||
        !httpQueryGet(request->query, "size", size_text, sizeof(size_text)) ||
        !parseU64(address_text, out_address) || !parseU64(size_text, out_size)) {
        connectionSendError(connection, "400 Bad Request", "invalid_request",
                            "The request needs valid address and size parameters.");
        return false;
    }
    if (*out_size == 0 || *out_size > MEMORY_READ_MAX) {
        connectionSendError(connection, "400 Bad Request", "invalid_request",
                            "The read size must be between 1 byte and 4 MiB.");
        return false;
    }
    return true;
}

void fsHeapInfoHandle(Connection* connection, const HttpRequest* request) {
    uint64_t address = 0;
    if (!readAddressParameter(request, &address)) {
        connectionSendError(connection, "400 Bad Request", "invalid_request",
                            "The request needs a valid 64-bit address parameter.");
        return;
    }
    MemoryRegionInfo info = {0};
    char message[128] = {0};
    const MemoryResult result =
        platformFsHeapInfo(address, &info, message, sizeof(message));
    if (result != MemoryResult_Ok) {
        sendFsHeapError(connection, result, message);
        return;
    }
    sendMemoryInfoResponse(connection, address, &info);
}

void fsHeapReadHandle(Connection* connection, const HttpRequest* request) {
    uint64_t address = 0;
    uint64_t size = 0;
    if (!readRangeParameters(connection, request, &address, &size)) {
        return;
    }
    MemoryRegionInfo info = {0};
    char message[128] = {0};
    MemoryResult result = platformFsHeapInfo(address, &info, message, sizeof(message));
    if (result != MemoryResult_Ok) {
        sendFsHeapError(connection, result, message);
        return;
    }
    if (!info.readable) {
        sendFsHeapError(connection, MemoryResult_NotReadable, message);
        return;
    }
    if (!rangeFitsRegion(&info, address, size)) {
        connectionSendError(connection, "422 Unprocessable Content", "fs_heap_invalid_range",
                            "The range crosses an FS heap region boundary.");
        return;
    }
    /* Probe before sending the HTTP headers: the kernel can refuse to map an
     * FS heap block (for example with 0xd401), and the client should receive
     * that reason instead of a zero-byte truncated transfer. */
    uint8_t probe = 0;
    char probe_message[128] = {0};
    const MemoryResult probe_result =
        platformFsHeapRead(address, 1, &probe, probe_message, sizeof(probe_message));
    if (probe_result != MemoryResult_Ok) {
        sendFsHeapError(connection, probe_result, probe_message);
        return;
    }
    streamMemoryRange(connection, address, size, platformFsHeapRead, "fs-heap");
}
