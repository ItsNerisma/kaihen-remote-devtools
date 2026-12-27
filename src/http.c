#include "http.h"

#include <string.h>
#include <strings.h>

static bool parseLength(const char* text, uint64_t* out) {
    if (*text == '\0') {
        return false;
    }
    uint64_t value = 0;
    for (; *text != '\0'; text++) {
        if (*text < '0' || *text > '9' || value > (UINT64_MAX - 9) / 10) {
            return false;
        }
        value = value * 10 + (uint64_t)(*text - '0');
    }
    *out = value;
    return true;
}

static bool parseRequestLine(char* line, HttpRequest* out) {
    char* first_space = strchr(line, ' ');
    char* last_space = strrchr(line, ' ');
    if (first_space == NULL || first_space == last_space ||
        strncmp(last_space + 1, "HTTP/1.", 7) != 0) {
        return false;
    }
    *first_space = '\0';
    *last_space = '\0';
    out->method = line;
    out->path = first_space + 1;
    char* query = strchr(first_space + 1, '?');
    if (query != NULL) {
        *query++ = '\0';
    }
    out->query = query != NULL ? query : "";
    return true;
}

static bool parseHeader(char* line, HttpRequest* out) {
    char* value = strchr(line, ':');
    if (value == NULL) {
        return false;
    }
    *value++ = '\0';
    value += strspn(value, " \t");
    size_t length = strlen(value);
    while (length > 0 && (value[length - 1] == ' ' || value[length - 1] == '\t')) {
        value[--length] = '\0';
    }
    if (strcasecmp(line, "Content-Length") == 0) {
        if (out->has_content_length) {
            return false;
        }
        out->has_content_length = true;
        return parseLength(value, &out->content_length);
    }
    if (strcasecmp(line, "Expect") == 0) {
        out->expects_continue = strcasecmp(value, "100-continue") == 0;
        return out->expects_continue;
    }
    if (strcasecmp(line, "X-Kaihen-Remote-Devtools") == 0) {
        out->from_cli = true;
    }
    return strcasecmp(line, "Transfer-Encoding") != 0;
}

bool httpParseHead(char* head, HttpRequest* out) {
    memset(out, 0, sizeof(*out));
    bool first = true;
    for (char* line = head;;) {
        char* end = strstr(line, "\r\n");
        if (end == NULL) {
            return false;
        }
        *end = '\0';
        if (end == line) {
            return !first;
        }
        if (first ? !parseRequestLine(line, out) : !parseHeader(line, out)) {
            return false;
        }
        first = false;
        line = end + 2;
    }
}

static int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool decodeValue(const char* text, size_t length, char* out, size_t capacity) {
    size_t written = 0;
    for (size_t i = 0; i < length; i++) {
        char c = text[i];
        if (c == '%') {
            if (length - i < 3) {
                return false;
            }
            const int high = hexDigit(text[i + 1]);
            const int low = hexDigit(text[i + 2]);
            if (high < 0 || low < 0 || (high == 0 && low == 0)) {
                return false;
            }
            c = (char)(high * 16 + low);
            i += 2;
        }
        if (written + 1 >= capacity) {
            return false;
        }
        out[written++] = c;
    }
    out[written] = '\0';
    return true;
}

bool httpQueryGet(const char* query, const char* name, char* out, size_t capacity) {
    const size_t name_length = strlen(name);
    while (*query != '\0') {
        const size_t length = strcspn(query, "&");
        if (length > name_length && query[name_length] == '=' &&
            memcmp(query, name, name_length) == 0) {
            return decodeValue(query + name_length + 1, length - name_length - 1,
                               out, capacity);
        }
        query += length;
        query += *query == '&';
    }
    return false;
}
