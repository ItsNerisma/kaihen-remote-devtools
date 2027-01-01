#include "platform.h"

#include <stdio.h>
#include <string.h>
#include <switch.h>

#include "input.h"
#include "sw2log.h"

#define INPUT_HDLS_WORK_BYTES 0x1000
#define INPUT_ATTACH_SETTLE_MS 100
#define INPUT_RETRY_COUNT 5
#define INPUT_RETRY_DELAY_MS 200
#define INPUT_PLAYER_PADS_MAX 4

/* Observed from hid:dbg once HID has removed the virtual controller, which it
 * does when the application has no free player slot. */
#define INPUT_RESULT_NOT_ATTACHED 0x1c24cau

/* Joy-Con 2 device types seen in hid:dbg on system 23.0.1. The SDK does not name them. */
#define INPUT_TYPE_JOYCON2_RIGHT 33
#define INPUT_TYPE_JOYCON2_LEFT 34

#define INPUT_LEFT_JOYCON_BUTTONS                                                     \
    (INPUT_BUTTON_L | INPUT_BUTTON_ZL | INPUT_BUTTON_MINUS | INPUT_BUTTON_L3 |        \
     INPUT_BUTTON_CAPTURE | INPUT_BUTTON_UP | INPUT_BUTTON_DOWN | INPUT_BUTTON_LEFT | \
     INPUT_BUTTON_RIGHT)
#define INPUT_RIGHT_JOYCON_BUTTONS (INPUT_BUTTON_ALL & ~INPUT_LEFT_JOYCON_BUTTONS)

typedef struct {
    HiddbgHdlsHandle handle;
    HiddbgHdlsState state; /* as HID had it before the command */
} AttachedJoyCon;

static _Alignas(0x1000) uint8_t g_work_buffer[INPUT_HDLS_WORK_BYTES];
static HiddbgHdlsSessionId g_session;
static HiddbgHdlsHandle g_handle;
static bool g_service_ready;
static bool g_work_ready;
static bool g_device_ready; /* the virtual Pro Controller is connected */

/* In handheld mode with both Joy-Con attached, input is written into them: a virtual
 * controller would be a new player, and applications would ask to choose one again. Do not
 * attach virtual Joy-Con with the Rail interface instead: that crashed HID on 23.0.1. */
static bool g_use_joycon;
static AttachedJoyCon g_left_joycon;
static AttachedJoyCon g_right_joycon;

static void setError(char* out, size_t size, const char* step, Result rc) {
    if (out != NULL && size > 0) {
        snprintf(out, size, "%s failed (0x%x)", step, (unsigned)rc);
    }
}

static void logResult(const char* step, Result rc) {
    if (R_FAILED(rc)) {
        logLine("input: %s rc=0x%08x", step, (unsigned)rc);
    }
}

static bool detachProController(void) {
    if (!g_device_ready) {
        return true;
    }
    const Result rc = hiddbgDetachHdlsVirtualDevice(g_handle);
    logResult("detach virtual controller", rc);
    g_device_ready = false;
    memset(&g_handle, 0, sizeof(g_handle));
    return R_SUCCEEDED(rc);
}

/* Returns whether every step succeeded. Everything is released either way. */
static bool releaseResources(void) {
    bool ok = detachProController();
    if (g_work_ready) {
        const Result rc = hiddbgReleaseHdlsWorkBuffer(g_session);
        logResult("release HDLS work buffer", rc);
        ok = ok && R_SUCCEEDED(rc);
        g_work_ready = false;
    }
    if (g_service_ready) {
        hiddbgExit();
        g_service_ready = false;
    }
    g_use_joycon = false;
    memset(&g_session, 0, sizeof(g_session));
    return ok;
}

static u64 toHidButtons(uint32_t buttons) {
    u64 hid = 0;
    if (buttons & INPUT_BUTTON_A) hid |= HidNpadButton_A;
    if (buttons & INPUT_BUTTON_B) hid |= HidNpadButton_B;
    if (buttons & INPUT_BUTTON_X) hid |= HidNpadButton_X;
    if (buttons & INPUT_BUTTON_Y) hid |= HidNpadButton_Y;
    if (buttons & INPUT_BUTTON_L) hid |= HidNpadButton_L;
    if (buttons & INPUT_BUTTON_R) hid |= HidNpadButton_R;
    if (buttons & INPUT_BUTTON_ZL) hid |= HidNpadButton_ZL;
    if (buttons & INPUT_BUTTON_ZR) hid |= HidNpadButton_ZR;
    if (buttons & INPUT_BUTTON_PLUS) hid |= HidNpadButton_Plus;
    if (buttons & INPUT_BUTTON_MINUS) hid |= HidNpadButton_Minus;
    if (buttons & INPUT_BUTTON_L3) hid |= HidNpadButton_StickL;
    if (buttons & INPUT_BUTTON_R3) hid |= HidNpadButton_StickR;
    if (buttons & INPUT_BUTTON_HOME) hid |= HiddbgNpadButton_Home;
    if (buttons & INPUT_BUTTON_CAPTURE) hid |= HiddbgNpadButton_Capture;
    if (buttons & INPUT_BUTTON_UP) hid |= HidNpadButton_Up;
    if (buttons & INPUT_BUTTON_DOWN) hid |= HidNpadButton_Down;
    if (buttons & INPUT_BUTTON_LEFT) hid |= HidNpadButton_Left;
    if (buttons & INPUT_BUTTON_RIGHT) hid |= HidNpadButton_Right;
    return hid;
}

static HidAnalogStickState stickState(uint8_t direction) {
    HidAnalogStickState state = {0, 0};
    if (direction == INPUT_STICK_UP || direction == INPUT_STICK_UP_RIGHT ||
        direction == INPUT_STICK_UP_LEFT) {
        state.y = JOYSTICK_MAX;
    } else if (direction == INPUT_STICK_DOWN || direction == INPUT_STICK_DOWN_RIGHT ||
               direction == INPUT_STICK_DOWN_LEFT) {
        state.y = JOYSTICK_MIN;
    }
    if (direction == INPUT_STICK_RIGHT || direction == INPUT_STICK_UP_RIGHT ||
        direction == INPUT_STICK_DOWN_RIGHT) {
        state.x = JOYSTICK_MAX;
    } else if (direction == INPUT_STICK_LEFT || direction == INPUT_STICK_UP_LEFT ||
               direction == INPUT_STICK_DOWN_LEFT) {
        state.x = JOYSTICK_MIN;
    }
    return state;
}

static Result sendProState(uint32_t buttons, uint8_t left, uint8_t right) {
    HiddbgHdlsState state;
    memset(&state, 0, sizeof(state));
    state.battery_level = 4;
    state.flags = BIT(0);
    state.buttons = toHidButtons(buttons);
    state.analog_stick_l = stickState(left);
    state.analog_stick_r = stickState(right);
    const Result rc = hiddbgSetHdlsState(g_handle, &state);
    logResult("set HDLS state", rc);
    return rc;
}

static Result sendJoyConState(uint32_t buttons, uint8_t left, uint8_t right) {
    HiddbgHdlsState state = g_left_joycon.state;
    state.buttons = toHidButtons(buttons & INPUT_LEFT_JOYCON_BUTTONS);
    state.analog_stick_l = stickState(left);
    const Result left_rc = hiddbgSetHdlsState(g_left_joycon.handle, &state);
    logResult("set left Joy-Con state", left_rc);

    /* Sent even after a failure, so that a neutral state releases both sides. */
    state = g_right_joycon.state;
    state.buttons = toHidButtons(buttons & INPUT_RIGHT_JOYCON_BUTTONS);
    state.analog_stick_r = stickState(right);
    const Result right_rc = hiddbgSetHdlsState(g_right_joycon.handle, &state);
    logResult("set right Joy-Con state", right_rc);
    return R_FAILED(left_rc) ? left_rc : right_rc;
}

static InputPlatformResult applyState(uint32_t buttons, uint8_t left, uint8_t right,
                                      char* message, size_t message_size) {
    if (!g_use_joycon && !g_device_ready) {
        if (message != NULL && message_size > 0) {
            snprintf(message, message_size, "The virtual controller is not connected.");
        }
        return InputPlatform_Failed;
    }
    const Result rc = g_use_joycon ? sendJoyConState(buttons, left, right)
                                   : sendProState(buttons, left, right);
    if (R_FAILED(rc)) {
        setError(message, message_size, "Applying the input", rc);
        return InputPlatform_Failed;
    }
    return InputPlatform_Ok;
}

/* Sends the neutral state to learn whether HID still has the Pro Controller.
 * Releases everything if it does not. */
static InputPlatformResult checkAttached(char* message, size_t message_size) {
    const Result rc = sendProState(0, INPUT_STICK_NONE, INPUT_STICK_NONE);
    if (R_SUCCEEDED(rc)) {
        return InputPlatform_Ok;
    }
    setError(message, message_size, "Applying the input", rc);
    const bool removed = R_VALUE(rc) == INPUT_RESULT_NOT_ATTACHED;
    if (removed) {
        g_device_ready = false;
    }
    releaseResources();
    return removed ? InputPlatform_Refused : InputPlatform_Failed;
}

static InputPlatformResult openSession(char* message, size_t message_size) {
    if (g_work_ready) {
        return InputPlatform_Ok;
    }
    memset(g_work_buffer, 0, sizeof(g_work_buffer));
    Result rc = hiddbgInitialize();
    if (R_FAILED(rc)) {
        logResult("initialize hid:dbg", rc);
        setError(message, message_size, "Opening the HID debug service", rc);
        return InputPlatform_Unavailable;
    }
    g_service_ready = true;

    HiddbgHdlsSessionId session = {0};
    rc = hiddbgAttachHdlsWorkBuffer(&session, g_work_buffer, sizeof(g_work_buffer));
    if (R_FAILED(rc)) {
        logResult("attach HDLS work buffer", rc);
        releaseResources();
        setError(message, message_size, "Preparing the virtual controller", rc);
        return InputPlatform_Failed;
    }
    g_session = session;
    g_work_ready = true;
    return InputPlatform_Ok;
}

static InputPlatformResult attachController(char* message, size_t message_size) {
    const InputPlatformResult opened = openSession(message, message_size);
    if (opened != InputPlatform_Ok) {
        return opened;
    }

    HiddbgHdlsDeviceInfo device;
    memset(&device, 0, sizeof(device));
    device.deviceType = HidDeviceType_FullKey3;
    device.npadInterfaceType = HidNpadInterfaceType_Bluetooth;
    device.singleColorBody = 0xffffffffu;
    device.singleColorButtons = 0xff000000u;
    device.colorLeftGrip = 0xffe6ff00u;
    device.colorRightGrip = 0xff002814u;

    HiddbgHdlsHandle handle = {0};
    const Result rc = hiddbgAttachHdlsVirtualDevice(&handle, &device);
    if (R_FAILED(rc)) {
        logResult("attach virtual controller", rc);
        releaseResources();
        setError(message, message_size, "Connecting the virtual controller", rc);
        return InputPlatform_Failed;
    }
    g_handle = handle;
    g_device_ready = true;

    const InputPlatformResult neutral = checkAttached(message, message_size);
    if (neutral != InputPlatform_Ok) {
        return neutral;
    }
    /* HID needs a few frames to publish the controller, or to remove it if the
     * application has no slot for it: attaching succeeds in both cases. */
    platformSleepMs(INPUT_ATTACH_SETTLE_MS);
    const InputPlatformResult settled = checkAttached(message, message_size);
    if (settled == InputPlatform_Ok) {
        logLine("input: virtual controller connected");
    }
    return settled;
}

/* In the dock, HID still lists the attached Joy-Con but applications do not receive
 * their input. If the mode is unknown, the virtual Pro Controller is the safe choice. */
static bool inHandheldMode(void) {
    Result rc = ommInitialize();
    if (R_FAILED(rc)) {
        logResult("initialize omm", rc);
        return false;
    }
    OmmOperationMode mode = OmmOperationMode_Console;
    rc = ommGetOperationMode(&mode);
    logResult("get operation mode", rc);
    ommExit();
    return R_SUCCEEDED(rc) && mode == OmmOperationMode_Handheld;
}

/* Needs an open session. Returns whether both Joy-Con 2 are attached to the console. */
static bool findAttachedJoyCon(void) {
    static HiddbgHdlsStateList list;
    memset(&list, 0, sizeof(list));
    const Result rc = hiddbgDumpHdlsStates(g_session, &list);
    if (R_FAILED(rc)) {
        logResult("list controllers", rc);
        /* The session may be dead: the Pro Controller must open a new one. */
        releaseResources();
        return false;
    }
    bool left_found = false;
    bool right_found = false;
    const int capacity = (int)(sizeof(list.entries) / sizeof(list.entries[0]));
    for (int i = 0; i < list.total_entries && i < capacity; i++) {
        const HiddbgHdlsStateListEntry* entry = &list.entries[i];
        if (entry->device.npadInterfaceType != HidNpadInterfaceType_Rail) {
            continue;
        }
        const AttachedJoyCon joycon = {entry->handle, entry->state};
        if (entry->device.deviceType == INPUT_TYPE_JOYCON2_LEFT) {
            g_left_joycon = joycon;
            left_found = true;
        } else if (entry->device.deviceType == INPUT_TYPE_JOYCON2_RIGHT) {
            g_right_joycon = joycon;
            right_found = true;
        }
    }
    return left_found && right_found;
}

/* Returns whether input now goes to the attached Joy-Con. */
static bool selectAttachedJoyCon(void) {
    const bool was_used = g_use_joycon;
    g_use_joycon = false;
    char message[128];
    if (!inHandheldMode() || openSession(message, sizeof(message)) != InputPlatform_Ok ||
        !findAttachedJoyCon()) {
        return false;
    }
    detachProController();
    g_use_joycon = true;
    if (!was_used) {
        logLine("input: using the attached Joy-Con");
    }
    return true;
}

/* Returns whether at least one controller was turned off. Joy-Con used as a
 * pair count as two. Joy-Con attached to the console are not player 1. */
static bool turnOffPlayerOne(void) {
    Result rc = hidsysInitialize();
    if (R_FAILED(rc)) {
        logResult("initialize hid:sys", rc);
        return false;
    }
    HidsysUniquePadId pads[INPUT_PLAYER_PADS_MAX];
    memset(pads, 0, sizeof(pads));
    s32 count = 0;
    rc = hidsysGetUniquePadsFromNpad(HidNpadIdType_No1, pads, INPUT_PLAYER_PADS_MAX, &count);
    logResult("list player 1 controllers", rc);
    if (R_FAILED(rc)) {
        count = 0;
    }
    bool turned_off = false;
    for (s32 i = 0; i < count && i < INPUT_PLAYER_PADS_MAX; i++) {
        rc = hidsysDisconnectUniquePad(pads[i]);
        logResult("turn off player 1 controller", rc);
        turned_off = turned_off || R_SUCCEEDED(rc);
    }
    hidsysExit();
    logLine("input: player 1 controllers=%d turned_off=%d", (int)count, turned_off ? 1 : 0);
    return turned_off;
}

InputPlatformResult platformInputEnsureConnected(bool* out_turned_off, char* message,
                                                 size_t message_size) {
    *out_turned_off = false;
    /* Checked for each command: the console may have been docked, or the Joy-Con removed. */
    if (selectAttachedJoyCon()) {
        return InputPlatform_Ok;
    }
    /* An application started since the last command may have removed the
     * controller. */
    if (g_device_ready && checkAttached(message, message_size) == InputPlatform_Ok) {
        return InputPlatform_Ok;
    }
    InputPlatformResult result = attachController(message, message_size);
    if (result != InputPlatform_Refused || !turnOffPlayerOne()) {
        return result;
    }
    *out_turned_off = true;
    /* The slot is only free once the controller has really disconnected. */
    for (int i = 0; i < INPUT_RETRY_COUNT && result == InputPlatform_Refused; i++) {
        platformSleepMs(INPUT_RETRY_DELAY_MS);
        result = attachController(message, message_size);
    }
    return result;
}

InputPlatformResult platformInputApply(uint32_t buttons, uint8_t left, uint8_t right,
                                       char* message, size_t message_size) {
    return applyState(buttons, left, right, message, message_size);
}

bool platformInputIsConnected(void) {
    return g_use_joycon || g_device_ready;
}

bool platformInputDisconnect(void) {
    const bool was_connected = platformInputIsConnected();
    const bool ok = releaseResources();
    if (was_connected) {
        logLine("input: disconnected ok=%d", ok ? 1 : 0);
    }
    return ok;
}
