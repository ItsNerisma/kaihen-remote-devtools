#pragma once

#include <stddef.h>
#include <stdint.h>

#include "connection.h"
#include "http.h"

/* The CLI compiles a sequence into fixed-size wire records. The layout is
 * independent of SDK structures: buttons (u32 LE), left stick direction (u8),
 * right stick direction (u8), reserved zero (u16 LE), duration (u32 LE). */
#define INPUT_STATE_BYTES 12
#define INPUT_MAX_STATES 1024
#define INPUT_MAX_BODY_BYTES (INPUT_MAX_STATES * INPUT_STATE_BYTES)
#define INPUT_MAX_DURATION_MS 60000

/* Button bits shared with cli/src/input.js. */
#define INPUT_BUTTON_A (1u << 0)
#define INPUT_BUTTON_B (1u << 1)
#define INPUT_BUTTON_X (1u << 2)
#define INPUT_BUTTON_Y (1u << 3)
#define INPUT_BUTTON_L (1u << 4)
#define INPUT_BUTTON_R (1u << 5)
#define INPUT_BUTTON_ZL (1u << 6)
#define INPUT_BUTTON_ZR (1u << 7)
#define INPUT_BUTTON_PLUS (1u << 8)
#define INPUT_BUTTON_MINUS (1u << 9)
#define INPUT_BUTTON_L3 (1u << 10)
#define INPUT_BUTTON_R3 (1u << 11)
#define INPUT_BUTTON_HOME (1u << 12)
#define INPUT_BUTTON_CAPTURE (1u << 13)
#define INPUT_BUTTON_UP (1u << 14)
#define INPUT_BUTTON_DOWN (1u << 15)
#define INPUT_BUTTON_LEFT (1u << 16)
#define INPUT_BUTTON_RIGHT (1u << 17)
#define INPUT_BUTTON_ALL ((1u << 18) - 1u)

/* Direction codes shared with cli/src/input.js. */
enum {
    INPUT_STICK_NONE = 0,
    INPUT_STICK_UP = 1,
    INPUT_STICK_UP_RIGHT = 2,
    INPUT_STICK_RIGHT = 3,
    INPUT_STICK_DOWN_RIGHT = 4,
    INPUT_STICK_DOWN = 5,
    INPUT_STICK_DOWN_LEFT = 6,
    INPUT_STICK_LEFT = 7,
    INPUT_STICK_UP_LEFT = 8,
    INPUT_STICK_MAX = INPUT_STICK_UP_LEFT,
};

/* POST /api/v1/input. The body contains one or more INPUT_STATE_BYTES records. */
void inputHandle(Connection* connection, const HttpRequest* request);

/* POST /api/v1/input/disconnect. Succeeds whether or not a controller exists. */
void inputDisconnectHandle(Connection* connection, const HttpRequest* request);

/* Releases the virtual controller when the server stops. */
void inputExit(void);
