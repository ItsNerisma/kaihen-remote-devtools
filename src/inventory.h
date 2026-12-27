#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Both match kaiHEN: names of 64 characters or more never start, and HEN
 * tracks at most 32 plugin processes. */
#define PLUGIN_NAME_SIZE 64
#define MAX_ACTIVE_PLUGINS 32
#define MAX_INSTALLED_PLUGINS 128

typedef struct {
    char name[PLUGIN_NAME_SIZE];
    /* Zero when HEN started the plugin but cannot tell which process it is. */
    uint64_t process_id;
} ActivePlugin;

/* A source with a non-empty error could not be read; ignore its plugins. */
typedef struct {
    char registry_error[96];
    /* False when running plugins may be missing from the list. */
    bool registry_complete;
    size_t active_count;
    ActivePlugin active[MAX_ACTIVE_PLUGINS];

    char sd_error[96];
    size_t installed_count;
    char installed[MAX_INSTALLED_PLUGINS][PLUGIN_NAME_SIZE];
} Inventory;

/* Compares names as the SD card does, ignoring ASCII case. */
bool pluginNamesEqual(const char* a, const char* b);

/* Return false when the list is full. Adding a name twice keeps the first. */
bool inventoryAddActive(Inventory* inventory, const char* name, uint64_t process_id);
bool inventoryAddInstalled(Inventory* inventory, const char* name);
bool inventoryHasActive(const Inventory* inventory, const char* name);

/* Writes the snapshot that cli/src/inventory.js reads. Returns its length, or
 * zero when it does not fit. */
size_t inventoryWriteJson(const Inventory* inventory, char* out, size_t capacity);
