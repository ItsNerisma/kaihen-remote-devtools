#include "notifications_nx.h"

#include <notify.h>
#include <switch.h>

#include "platform.h"
#include "sw2log.h"

/* What sw2-notify-lib accepts from one program. */
#define MAX_CARDS 6u
#define ICON_SIZE_PX 40u
#define CLEAR_STEP_MS 1000u
#define CLEAR_POLL_MS 20u

/* Raw RGBA8, at the size that the library draws. */
static const uint8_t g_icon[] = {
#embed "../assets/lulu-40x40.rgba"
};
_Static_assert(sizeof(g_icon) == ICON_SIZE_PX * ICON_SIZE_PX * 4, "square RGBA8 icon");

extern char* fake_heap_end;

/* The latest cards, some of which may be over. */
static NotifyId g_cards[MAX_CARDS];
static size_t g_next_card;

static void logMessage(const char* message) {
    logLine("%s", message);
}

void platformNotify(const char* title, const char* text) {
    // Started by the first notification. Later calls do nothing.
    notifySetLogger(logMessage, false);
    if (!notifyInitialize()) {
        return;
    }
    const NotifyId id = notifyShow(&(Notification){
        .title = title,
        .text = text,
        .icon_rgba = g_icon,
        .icon_size_px = ICON_SIZE_PX,
        .markdown = true,
    });
    if (id == 0) {
        logLine("notify: refused \"%s: %s\"", title, text);
        return;
    }
    g_cards[g_next_card] = id;
    g_next_card = (g_next_card + 1) % MAX_CARDS;
}

static bool noCardWaits(void) {
    for (size_t i = 0; i < MAX_CARDS; i++) {
        if (notifyGetState(g_cards[i]) == NotifyState_Waiting) {
            return false;
        }
    }
    return true;
}

/* The library grows the heap past malloc's part while it draws. */
static bool isMemoryReturned(void) {
    MemoryInfo next;
    u32 page_info;
    return R_SUCCEEDED(svcQueryMemory(&next, &page_info, (uintptr_t)fake_heap_end)) &&
           (next.type & 0xFF) == MemType_Unmapped;
}

static bool waitUntil(bool (*condition)(void)) {
    const uint64_t deadline_ms = platformNowMs() + CLEAR_STEP_MS;
    while (!condition()) {
        if (platformNowMs() >= deadline_ms) {
            return false;
        }
        platformSleepMs(CLEAR_POLL_MS);
    }
    return true;
}

/* notifyExit would also return the memory, but it can wait forever for a plugin whose
 * service does not answer, and this server must stay able to kill that plugin. */
void notificationsClear(void) {
    /* The library may be about to borrow the memory for a waiting card, even if it is
     * closed now. Once the card is visible, the memory shows when it is over. */
    (void)waitUntil(noCardWaits);
    for (size_t i = 0; i < MAX_CARDS; i++) {
        notifyClose(g_cards[i]);
        g_cards[i] = 0;
    }
    if (!waitUntil(isMemoryReturned)) {
        logLine("notify: the display memory is still in use");
    }
}

void notificationsExit(void) {
    notifyExit();
}
