#include "platform.h"

#include <stdio.h>
#include <string.h>
#include <switch.h>

#include "input.h"
#include "sw2log.h"

#define INPUT_HDLS_WORK_BYTES 0x1000
#define INPUT_ATTACH_SETTLE_MS 100

static _Alignas(0x1000) uint8_t g_work_buffer[INPUT_HDLS_WORK_BYTES];
static HiddbgHdlsSessionId g_session;
static HiddbgHdlsHandle g_handle;
static bool g_service_ready;
static bool g_work_ready;
static bool g_device_ready;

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

static void releaseResources(bool detach) {
    if (detach && g_device_ready) {
        const Result rc = hiddbgDetachHdlsVirtualDevice(g_handle);
        logResult("detach virtual controller", rc);
        g_device_ready = false;
    }
    if (g_work_ready) {
        const Result rc = hiddbgReleaseHdlsWorkBuffer(g_session);
        logResult("release HDLS work buffer", rc);
        g_work_ready = false;
    }
    if (g_service_ready) {
        hiddbgExit();
        g_service_ready = false;
    }
    memset(&g_session, 0, sizeof(g_session));
    memset(&g_handle, 0, sizeof(g_handle));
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

static InputPlatformResult applyState(uint32_t buttons, uint8_t left, uint8_t right,
                                      char* message, size_t message_size) {
    if (!g_device_ready) {
        if (message != NULL && message_size > 0) {
            snprintf(message, message_size, "The virtual controller is not connected.");
        }
        return InputPlatform_Failed;
    }
    HiddbgHdlsState state;
    memset(&state, 0, sizeof(state));
    state.battery_level = 4;
    state.flags = BIT(0);
    state.buttons = toHidButtons(buttons);
    state.analog_stick_l = stickState(left);
    state.analog_stick_r = stickState(right);
    const Result rc = hiddbgSetHdlsState(g_handle, &state);
    if (R_FAILED(rc)) {
        logResult("set HDLS state", rc);
        setError(message, message_size, "Applying the input", rc);
        return InputPlatform_Failed;
    }
    return InputPlatform_Ok;
}

InputPlatformResult platformInputEnsureConnected(char* message, size_t message_size) {
    if (g_device_ready) {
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
        releaseResources(false);
        setError(message, message_size, "Preparing the virtual controller", rc);
        return InputPlatform_Failed;
    }
    g_session = session;
    g_work_ready = true;

    HiddbgHdlsDeviceInfo device;
    memset(&device, 0, sizeof(device));
    device.deviceType = HidDeviceType_FullKey3;
    device.npadInterfaceType = HidNpadInterfaceType_Bluetooth;
    device.singleColorBody = 0xffffffffu;
    device.singleColorButtons = 0xff000000u;
    device.colorLeftGrip = 0xffe6ff00u;
    device.colorRightGrip = 0xff002814u;

    HiddbgHdlsHandle handle = {0};
    rc = hiddbgAttachHdlsVirtualDevice(&handle, &device);
    if (R_FAILED(rc)) {
        logResult("attach virtual controller", rc);
        releaseResources(false);
        setError(message, message_size, "Connecting the virtual controller", rc);
        return InputPlatform_Failed;
    }
    g_handle = handle;
    g_device_ready = true;

    const InputPlatformResult neutral =
        applyState(0, INPUT_STICK_NONE, INPUT_STICK_NONE, message, message_size);
    if (neutral != InputPlatform_Ok) {
        releaseResources(true);
        return neutral;
    }
    // Give HID a few frames to publish the new controller before its first input.
    platformSleepMs(INPUT_ATTACH_SETTLE_MS);
    logLine("input: virtual controller connected");
    return InputPlatform_Ok;
}

InputPlatformResult platformInputApply(uint32_t buttons, uint8_t left, uint8_t right,
                                       char* message, size_t message_size) {
    return applyState(buttons, left, right, message, message_size);
}

bool platformInputIsConnected(void) {
    return g_device_ready;
}

bool platformInputDisconnect(void) {
    bool ok = true;
    if (g_device_ready) {
        const Result rc = hiddbgDetachHdlsVirtualDevice(g_handle);
        if (R_FAILED(rc)) {
            logResult("detach virtual controller", rc);
            ok = false;
        }
    }
    if (g_work_ready) {
        const Result rc = hiddbgReleaseHdlsWorkBuffer(g_session);
        if (R_FAILED(rc)) {
            logResult("release HDLS work buffer", rc);
            ok = false;
        }
    }
    if (g_service_ready) {
        hiddbgExit();
    }
    const bool was_connected = g_device_ready;
    g_device_ready = false;
    g_work_ready = false;
    g_service_ready = false;
    memset(&g_session, 0, sizeof(g_session));
    memset(&g_handle, 0, sizeof(g_handle));
    if (was_connected) {
        logLine("input: virtual controller disconnected ok=%d", ok ? 1 : 0);
    }
    return ok;
}
