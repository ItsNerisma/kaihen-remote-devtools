#include "files.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "platform.h"
#include "sw2log.h"

/* A transfer has no total limit, only one on the time without progress. */
#define IDLE_DEADLINE_MS 10000
#define PART_SUFFIX ".kdt-part"
#define OLD_SUFFIX ".kdt-old"
#define PATH_MAX_LENGTH 700
#define FILE_NAME_MAX_LENGTH 240
/* FAT32 cannot hold a file of 4 GiB. */
#define UPLOAD_MAX_BYTES UINT32_MAX

static _Alignas(4096) char g_chunk[64 * 1024];

static bool hasSuffix(const char* text, const char* suffix) {
    const size_t length = strlen(text);
    const size_t suffix_length = strlen(suffix);
    return length >= suffix_length &&
           pluginNamesEqual(text + length - suffix_length, suffix);
}

/* Accepts "/folder/file". Names that end with a dot or a space are refused:
 * FAT drops those characters, so such a path would name another file. */
static bool isValidPath(const char* path) {
    if (path[0] != '/' || strlen(path) > PATH_MAX_LENGTH) {
        return false;
    }
    for (const char* name = path + 1;;) {
        const size_t length = strcspn(name, "/");
        if (length == 0 || length > FILE_NAME_MAX_LENGTH ||
            name[length - 1] == '.' || name[length - 1] == ' ') {
            return false;
        }
        for (size_t i = 0; i < length; i++) {
            if ((unsigned char)name[i] < 0x20 || strchr("\\:*?\"<>|", name[i]) != NULL) {
                return false;
            }
        }
        if (name[length] == '\0') {
            return true;
        }
        name += length + 1;
    }
}

/* /Nintendo holds the console's own encrypted content. */
static bool isWriteAllowed(const char* path) {
    char top[sizeof("Nintendo")] = {0};
    const size_t length = strcspn(path + 1, "/");
    if (length < sizeof(top)) {
        memcpy(top, path + 1, length);
    }
    return !pluginNamesEqual(top, "Nintendo") && !hasSuffix(path, PART_SUFFIX) &&
           !hasSuffix(path, OLD_SUFFIX);
}

static void sendFileError(Connection* connection, FileResult result, const char* step) {
    char message[128];
    switch (result) {
    case FileResult_NotFound:
        connectionSendError(connection, "404 Not Found", "file_not_found",
                            "No such file on the SD card.");
        return;
    case FileResult_InUse:
        connectionSendError(connection, "409 Conflict", "file_in_use",
                            "Another program on the console has this file open.");
        return;
    case FileResult_NoSpace:
        connectionSendError(connection, "507 Insufficient Storage", "no_space",
                            "Not enough free space on the SD card.");
        return;
    default:
        snprintf(message, sizeof(message), "The SD card failed while %s.", step);
        connectionSendError(connection, "500 Internal Server Error", "sd_error", message);
    }
}

static void suffixedPath(char out[PLATFORM_PATH_SIZE], const char* path, const char* suffix) {
    /* Checked paths are never longer, so nothing is cut. */
    snprintf(out, PLATFORM_PATH_SIZE, "%.*s%s", PATH_MAX_LENGTH, path, suffix);
}

/* A power loss between the two renames of a replacement leaves the previous
 * file under its temporary name. Put it back. */
static void recoverPrevious(const char* path) {
    char old_path[PLATFORM_PATH_SIZE];
    bool is_directory;
    suffixedPath(old_path, path, OLD_SUFFIX);
    if (platformFindEntry(path, &is_directory) == FileResult_NotFound &&
        platformFindEntry(old_path, &is_directory) == FileResult_Ok && !is_directory) {
        const FileResult result = platformRenameFile(old_path, path);
        logLine("files: restored %s result=%d", path, (int)result);
    }
}

/* Reads and checks "path", then opens the SD card. Sends the error itself. */
static bool openRequestedPath(Connection* connection, const HttpRequest* request,
                              char path[PLATFORM_PATH_SIZE]) {
    if (!httpQueryGet(request->query, "path", path, PLATFORM_PATH_SIZE) ||
        !isValidPath(path)) {
        connectionSendError(connection, "400 Bad Request", "invalid_path",
                            "The SD card path must be absolute, such as /switch/file.txt.");
        return false;
    }
    if (!platformSdOpen()) {
        connectionSendError(connection, "503 Service Unavailable", "sd_unavailable",
                            "The SD card is not available.");
        return false;
    }
    recoverPrevious(path);
    return true;
}

static void sendOpenFile(Connection* connection, uint64_t size) {
    connectionExtendDeadline(connection, IDLE_DEADLINE_MS);
    if (!connectionSendHead(connection, "200 OK", "application/octet-stream", size)) {
        return;
    }
    for (uint64_t offset = 0; offset < size;) {
        const uint64_t left = size - offset;
        const size_t count = left < sizeof(g_chunk) ? (size_t)left : sizeof(g_chunk);
        /* After a failed read, closing early tells the client: it has received
         * fewer bytes than Content-Length. */
        if (platformReadFile(offset, g_chunk, count) != FileResult_Ok) {
            logLine("files: read failed at %" PRIu64, offset);
            return;
        }
        connectionExtendDeadline(connection, IDLE_DEADLINE_MS);
        if (!connectionSend(connection, g_chunk, count)) {
            return;
        }
        offset += count;
    }
}

void filesDownload(Connection* connection, const HttpRequest* request) {
    char path[PLATFORM_PATH_SIZE];
    if (!openRequestedPath(connection, request, path)) {
        return;
    }
    bool is_directory = false;
    uint64_t size = 0;
    FileResult result = platformFindEntry(path, &is_directory);
    if (result == FileResult_Ok && is_directory) {
        connectionSendError(connection, "409 Conflict", "is_a_folder",
                            "This path is a folder. Transfers take one file.");
    } else {
        if (result == FileResult_Ok) {
            result = platformOpenForRead(path, &size);
        }
        if (result == FileResult_Ok) {
            sendOpenFile(connection, size);
            (void)platformCloseFile();
        } else {
            sendFileError(connection, result, "opening the file");
        }
    }
    platformSdClose();
}

static FileResult makeParentFolders(const char* path) {
    char folder[PLATFORM_PATH_SIZE];
    snprintf(folder, sizeof(folder), "%s", path);
    for (char* slash = strchr(folder + 1, '/'); slash != NULL; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        const FileResult result = platformMakeDirectory(folder);
        if (result != FileResult_Ok && result != FileResult_Exists) {
            return result;
        }
        *slash = '/';
    }
    return FileResult_Ok;
}

/* Returns false when the client is gone; write errors go to out_result. */
static bool receiveBody(Connection* connection, uint64_t size, FileResult* out_result) {
    *out_result = FileResult_Ok;
    for (uint64_t offset = 0; offset < size;) {
        /* Fill the chunk: many small SD writes would be slow. */
        const uint64_t left = size - offset;
        const size_t wanted = left < sizeof(g_chunk) ? (size_t)left : sizeof(g_chunk);
        for (size_t filled = 0; filled < wanted;) {
            connectionExtendDeadline(connection, IDLE_DEADLINE_MS);
            const size_t count = connectionReceive(connection, g_chunk + filled, wanted - filled);
            if (count == 0) {
                return false;
            }
            filled += count;
        }
        *out_result = platformWriteFile(offset, g_chunk, wanted);
        if (*out_result != FileResult_Ok) {
            return true;
        }
        offset += wanted;
    }
    return true;
}

/* The SD card cannot rename onto an existing file, so the previous one moves
 * aside first and comes back if the new one cannot take its place. */
static FileResult moveIntoPlace(const char* part_path, const char* path, bool replaces) {
    char old_path[PLATFORM_PATH_SIZE];
    suffixedPath(old_path, path, OLD_SUFFIX);
    if (replaces) {
        (void)platformDeleteFile(old_path);
        const FileResult result = platformRenameFile(path, old_path);
        if (result != FileResult_Ok) {
            return result;
        }
    }
    const FileResult result = platformRenameFile(part_path, path);
    if (replaces) {
        if (result == FileResult_Ok) {
            (void)platformDeleteFile(old_path);
        } else {
            recoverPrevious(path);
        }
    }
    return result;
}

static void receiveFile(Connection* connection, const HttpRequest* request,
                        const char* path, bool replaces) {
    char part_path[PLATFORM_PATH_SIZE];
    suffixedPath(part_path, path, PART_SUFFIX);
    FileResult result = makeParentFolders(path);
    if (result != FileResult_Ok) {
        sendFileError(connection, result == FileResult_NotFound ? FileResult_Failed : result,
                      "creating the folder");
        return;
    }
    (void)platformDeleteFile(part_path);
    result = platformCreateFile(part_path, request->content_length);
    if (result != FileResult_Ok) {
        sendFileError(connection, result, "creating the file");
        return;
    }

    static const char go_ahead[] = "HTTP/1.1 100 Continue\r\n\r\n";
    // Reserving the space may have used up the time allowed for the head.
    connectionExtendDeadline(connection, IDLE_DEADLINE_MS);
    const bool received =
        (!request->expects_continue ||
         connectionSend(connection, go_ahead, sizeof(go_ahead) - 1)) &&
        receiveBody(connection, request->content_length, &result);
    const FileResult close_result = platformCloseFile();
    if (result == FileResult_Ok) {
        result = close_result;
    }
    if (received && result == FileResult_Ok) {
        result = moveIntoPlace(part_path, path, replaces);
    }
    if (!received || result != FileResult_Ok) {
        (void)platformDeleteFile(part_path);
        logLine("files: upload to %s failed, received=%d result=%d", path, received, (int)result);
    }
    connectionExtendDeadline(connection, IDLE_DEADLINE_MS);
    if (!received) {
        return;
    }
    if (result != FileResult_Ok) {
        sendFileError(connection, result, "writing the file");
        return;
    }
    logLine("files: wrote %s, %" PRIu64 " bytes", path, request->content_length);
    char body[96];
    const int size = snprintf(body, sizeof(body), "{\"size\":%" PRIu64 ",\"replaced\":%s}",
                              request->content_length, replaces ? "true" : "false");
    connectionSendJson(connection, "200 OK", body, (size_t)size);
}

void filesUpload(Connection* connection, const HttpRequest* request) {
    char path[PLATFORM_PATH_SIZE];
    char overwrite[2];
    if (!request->has_content_length) {
        connectionSendError(connection, "411 Length Required", "invalid_request",
                            "An upload needs a Content-Length header.");
        return;
    }
    if (request->content_length > UPLOAD_MAX_BYTES) {
        connectionSendError(connection, "413 Content Too Large", "file_too_large",
                            "The SD card cannot hold a file of 4 GiB or more.");
        return;
    }
    if (!openRequestedPath(connection, request, path)) {
        return;
    }
    bool is_directory = false;
    const FileResult found = platformFindEntry(path, &is_directory);
    if (!isWriteAllowed(path)) {
        connectionSendError(connection, "403 Forbidden", "forbidden_path",
                            "This path cannot be changed.");
    } else if (found == FileResult_Ok && is_directory) {
        connectionSendError(connection, "409 Conflict", "is_a_folder",
                            "This path is a folder. End it with a file name.");
    } else if (found == FileResult_Ok &&
               !httpQueryGet(request->query, "overwrite", overwrite, sizeof(overwrite))) {
        connectionSendError(connection, "409 Conflict", "file_exists",
                            "This file already exists. Use --overwrite to replace it.");
    } else if (found != FileResult_Ok && found != FileResult_NotFound) {
        sendFileError(connection, found, "reading the folder");
    } else {
        receiveFile(connection, request, path, found == FileResult_Ok);
    }
    platformSdClose();
}

void filesDelete(Connection* connection, const HttpRequest* request) {
    char path[PLATFORM_PATH_SIZE];
    char recursive_text[2];
    const bool recursive = httpQueryGet(request->query, "recursive", recursive_text,
                                        sizeof(recursive_text)) &&
                           recursive_text[0] == '1';
    if (!openRequestedPath(connection, request, path)) {
        return;
    }
    bool is_directory = false;
    FileResult result = platformFindEntry(path, &is_directory);
    if (!isWriteAllowed(path)) {
        connectionSendError(connection, "403 Forbidden", "forbidden_path",
                            "This path cannot be changed.");
    } else {
        if (result == FileResult_Ok) {
            result = is_directory ? platformDeleteFolder(path, recursive)
                                  : platformDeleteFile(path);
            // Deleting a large folder may have used up the request's time.
            connectionExtendDeadline(connection, IDLE_DEADLINE_MS);
        }
        if (result == FileResult_Ok) {
            logLine("files: deleted %s", path);
            static const char body[] = "{}";
            connectionSendJson(connection, "200 OK", body, sizeof(body) - 1);
        } else if (result == FileResult_NotEmpty) {
            connectionSendError(connection, "409 Conflict", "folder_not_empty",
                                "This folder is not empty. Use --recursive to delete everything in it.");
        } else if (is_directory && recursive) {
            connectionSendError(connection, "500 Internal Server Error", "delete_incomplete",
                                "The folder could not be fully deleted. Some of its files may be gone.");
        } else {
            sendFileError(connection, result, "deleting");
        }
    }
    platformSdClose();
}
