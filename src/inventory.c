#include "inventory.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char* data;
    size_t capacity;
    size_t length;
    bool overflow;
} JsonWriter;

static char lowerAscii(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

bool pluginNamesEqual(const char* a, const char* b) {
    while (*a != '\0' && lowerAscii(*a) == lowerAscii(*b)) {
        a++;
        b++;
    }
    return lowerAscii(*a) == lowerAscii(*b);
}

bool inventoryHasActive(const Inventory* inventory, const char* name) {
    for (size_t i = 0; i < inventory->active_count; i++) {
        if (pluginNamesEqual(inventory->active[i].name, name)) {
            return true;
        }
    }
    return false;
}

bool inventoryAddActive(Inventory* inventory, const char* name, uint64_t process_id) {
    if (inventoryHasActive(inventory, name)) {
        return true;
    }
    if (inventory->active_count == MAX_ACTIVE_PLUGINS) {
        return false;
    }
    ActivePlugin* plugin = &inventory->active[inventory->active_count++];
    snprintf(plugin->name, sizeof(plugin->name), "%s", name);
    plugin->process_id = process_id;
    return true;
}

bool inventoryAddInstalled(Inventory* inventory, const char* name) {
    for (size_t i = 0; i < inventory->installed_count; i++) {
        if (pluginNamesEqual(inventory->installed[i], name)) {
            return true;
        }
    }
    if (inventory->installed_count == MAX_INSTALLED_PLUGINS) {
        return false;
    }
    char* slot = inventory->installed[inventory->installed_count++];
    snprintf(slot, PLUGIN_NAME_SIZE, "%s", name);
    return true;
}

__attribute__((format(printf, 2, 3)))
static void writeText(JsonWriter* json, const char* format, ...) {
    if (json->overflow) {
        return;
    }
    const size_t available = json->capacity - json->length;
    va_list args;
    va_start(args, format);
    const int written = vsnprintf(json->data + json->length, available, format, args);
    va_end(args);
    if (written < 0 || (size_t)written >= available) {
        json->overflow = true;
        return;
    }
    json->length += (size_t)written;
}

static void writeString(JsonWriter* json, const char* text) {
    writeText(json, "\"");
    for (; *text != '\0'; text++) {
        const unsigned char byte = (unsigned char)*text;
        if (byte == '"' || byte == '\\') {
            writeText(json, "\\%c", byte);
        } else if (byte < 0x20) {
            writeText(json, "\\u%04x", byte);
        } else {
            writeText(json, "%c", byte);
        }
    }
    writeText(json, "\"");
}

static void writeUnavailable(JsonWriter* json, const char* reason) {
    writeText(json, "{\"available\":false,\"reason\":");
    writeString(json, reason);
    writeText(json, "}");
}

static void writeRegistry(JsonWriter* json, const Inventory* inventory) {
    if (inventory->registry_error[0] != '\0') {
        writeUnavailable(json, inventory->registry_error);
        return;
    }
    writeText(json, "{\"available\":true,\"complete\":%s,\"plugins\":[",
              inventory->registry_complete ? "true" : "false");
    for (size_t i = 0; i < inventory->active_count; i++) {
        const ActivePlugin* plugin = &inventory->active[i];
        writeText(json, "%s{\"name\":", i == 0 ? "" : ",");
        writeString(json, plugin->name);
        // A JSON number would lose precision above 2^53, so the PID is a string.
        if (plugin->process_id != 0) {
            writeText(json, ",\"pid\":\"%" PRIu64 "\"}", plugin->process_id);
        } else {
            writeText(json, ",\"pid\":null}");
        }
    }
    writeText(json, "]}");
}

static void writeSd(JsonWriter* json, const Inventory* inventory) {
    if (inventory->sd_error[0] != '\0') {
        writeUnavailable(json, inventory->sd_error);
        return;
    }
    writeText(json, "{\"available\":true,\"plugins\":[");
    for (size_t i = 0; i < inventory->installed_count; i++) {
        writeText(json, "%s", i == 0 ? "" : ",");
        writeString(json, inventory->installed[i]);
    }
    writeText(json, "]}");
}

size_t inventoryWriteJson(const Inventory* inventory, char* out, size_t capacity) {
    JsonWriter json = {.data = out, .capacity = capacity};
    writeText(&json, "{\"registry\":");
    writeRegistry(&json, inventory);
    writeText(&json, ",\"sd\":");
    writeSd(&json, inventory);
    writeText(&json, "}");
    return json.overflow ? 0 : json.length;
}
