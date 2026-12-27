#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The strings point into the parsed buffer. */
typedef struct {
    const char* method;
    const char* path;
    const char* query; /* Without the '?'; empty when there is none. */
    bool has_content_length;
    uint64_t content_length;
    bool expects_continue;
    /* The X-Kaihen-Remote-Devtools header is present. */
    bool from_cli;
} HttpRequest;

/* Parses a request head that ends with an empty line, modifying it in place.
 * Returns false when it is malformed or uses a transfer encoding. */
bool httpParseHead(char* head, HttpRequest* out);

/* Copies the percent-decoded value of a query parameter. Returns false when it
 * is missing, malformed, contains a NUL or does not fit. */
bool httpQueryGet(const char* query, const char* name, char* out, size_t capacity);
