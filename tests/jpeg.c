#include "encode_jpeg.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t frame[CAPTURE_NV12_BYTES];
static uint8_t jpeg[2 * 1024 * 1024];

static void checkDelta(VideoMode mode, int last_tile) {
    static uint8_t previous[CAPTURE_NV12_BYTES];
    memcpy(previous, frame, sizeof(frame));
    VideoEncoder* encoder = openVideoEncoder(mode);
    assert(encoder);
    size_t full = encodeVideoFrame(encoder, frame, NULL, jpeg, sizeof(jpeg));
    assert(full > 2);
    assert(!encodeVideoFrame(encoder, frame, NULL, jpeg, full - 1));
    assert(encodeVideoFrame(encoder, frame, NULL, jpeg, full) == full);
    // Padding belongs to neither plane's visible pixels.
    previous[CAPTURE_WIDTH]++;
    assert(encodeVideoFrame(encoder, frame, previous, jpeg, 2) == 2);
    assert(jpeg[0] == 0 && jpeg[1] == 0);
    // A chroma-only change in the bottom right must refresh the last tile, including EOI.
    previous[sizeof(previous) - CAPTURE_STRIDE_BYTES + CAPTURE_WIDTH - 1] = 0;
    size_t n = encodeVideoFrame(encoder, frame, previous, jpeg, sizeof(jpeg));
    assert(n > 6 && (jpeg[2] | jpeg[3] << 8) == last_tile);
    assert(n == 6u + jpeg[4] + (jpeg[5] << 8));
    assert(jpeg[n - 2] == 0xff && jpeg[n - 1] == 0xd9);
    closeVideoEncoder(encoder);
}

int main(int argc, char** argv) {
    // Two gray panels. Row padding is black, so a wrong stride is visible.
    for (size_t y = 0; y < CAPTURE_HEIGHT; y++) {
        uint8_t* row = frame + y * CAPTURE_STRIDE_BYTES;
        memset(row, 32, CAPTURE_WIDTH / 2);
        memset(row + CAPTURE_WIDTH / 2, 224, CAPTURE_WIDTH / 2);
    }
    memset(frame + CAPTURE_Y_BYTES, 128, CAPTURE_Y_BYTES / 2);
    checkDelta(DELTA_720, 359);
    checkDelta(DELTA_1080, 543);
    assert(!encodeScreenshot(frame, sizeof(frame) - 1, jpeg, sizeof(jpeg)));
    assert(!encodeScreenshot(frame, sizeof(frame), jpeg, 50));
    const size_t n = encodeScreenshot(frame, sizeof(frame), jpeg, sizeof(jpeg));
    assert(n > 4 && n <= sizeof(jpeg));
    assert(jpeg[0] == 0xff && jpeg[1] == 0xd8);
    assert(jpeg[n - 2] == 0xff && jpeg[n - 1] == 0xd9);
    jpeg[n - 1] = 0;
    assert(!encodeScreenshot(frame, sizeof(frame), jpeg, n - 1));
    assert(jpeg[n - 1] == 0);
    assert(encodeScreenshot(frame, sizeof(frame), jpeg, n) == n);
    if (argc == 2 && strcmp(argv[1], "--stdout") == 0) {
        return fwrite(jpeg, 1, n, stdout) == n ? 0 : 1;
    }
    return 0;
}
