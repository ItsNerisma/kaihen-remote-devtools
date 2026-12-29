#include "video_probe.h"

#include <string.h>

#include "encode_jpeg.h"
#include "platform.h"

// A still picture, a moving bar, then a scene change. Force one late frame.
static uint8_t frames[3][CAPTURE_NV12_BYTES];

static bool beginPattern(void* source) {
    const unsigned n = *(unsigned*)source;
    uint8_t* nv12 = frames[n % 3];
    const unsigned x = n < 20 ? 0 : (n - 20) * 12 % 1800;
    for (unsigned y = 0; y < CAPTURE_HEIGHT; y++) {
        uint8_t* row = nv12 + y * CAPTURE_STRIDE_BYTES;
        memset(row, n < 100 ? 64 : 105, CAPTURE_WIDTH);
        memset(row + x, 202, 120);
    }
    for (unsigned i = CAPTURE_Y_BYTES; i < CAPTURE_NV12_BYTES; i += 2) {
        nv12[i] = 100;
        nv12[i + 1] = 150;
    }
    return true;
}

static const uint8_t* finishPattern(void* source) {
    unsigned* index = source;
    const unsigned n = (*index)++;
    if (n == 30) {
        platformSleepMs(180);
    }
    return frames[n % 3];
}

void sendVideoProbe(Connection* connection, const HttpRequest* request) {
    unsigned index = 0;
    VideoSource source = {&index, beginPattern, finishPattern};
    streamVideo(connection, source, request);
}
