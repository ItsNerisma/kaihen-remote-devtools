#include "encode_jpeg.h"

#include <stdlib.h>
#include <string.h>

// OunceDVR v1.0.1, stream-module/source/nv12_jpeg.h (MIT).
#include "nv12_jpeg.h"

#define VIDEO_WIDTH 1280u
#define VIDEO_HEIGHT 720u

// Each row has eight JPEG restart intervals: 10 MCUs each at 720p, 15 at 1080p.
#define TILE_WIDTH 160u
#define TILE_HEIGHT 16u
#define SOURCE_WIDTH (TILE_WIDTH * 3 / 2)
#define SOURCE_HEIGHT (TILE_HEIGHT * 3 / 2)
#define COLUMNS (VIDEO_WIDTH / TILE_WIDTH)
#define NATIVE_ROWS ((CAPTURE_HEIGHT + TILE_HEIGHT - 1) / TILE_HEIGHT)

struct VideoEncoder {
    Nv12JpegCtx jpeg;
    VideoMode mode;
    uint8_t workspace[];
};

static size_t encode(const Nv12JpegCtx* encoder, const uint8_t* y, const uint8_t* uv,
                     unsigned width, unsigned height, unsigned stride, uint8_t* out, size_t capacity) {
    const size_t header = nv12_jpeg_write_header(encoder, width, height, 0, out, capacity);
    if (!header) {
        return 0;
    }
    const size_t body = nv12_jpeg_encode_band(encoder, y, stride, uv, stride, width, height,
                                               0, (height + 15) / 16, -1, out + header, capacity - header);
    return body == 0 ? 0 : header + body;
}

size_t encodeScreenshot(const uint8_t* nv12, size_t bytes, uint8_t* out, size_t capacity) {
    if (bytes < CAPTURE_NV12_BYTES) {
        return 0;
    }
    Nv12JpegCtx* encoder = malloc(sizeof(*encoder));
    if (encoder == NULL) {
        return 0;
    }
    nv12_jpeg_init(encoder, 90);
    const size_t size = encode(encoder, nv12, nv12 + CAPTURE_Y_BYTES, CAPTURE_WIDTH,
                               CAPTURE_HEIGHT, CAPTURE_STRIDE_BYTES, out, capacity);
    free(encoder);
    return size;
}

VideoEncoder* openVideoEncoder(VideoMode mode) {
    const size_t pixels = mode == MJPEG_720 ? VIDEO_WIDTH * VIDEO_HEIGHT :
                          mode == DELTA_720 ? TILE_WIDTH * TILE_HEIGHT : 0;
    VideoEncoder* encoder = malloc(sizeof(*encoder) + pixels * 3 / 2);
    if (encoder) {
        encoder->mode = mode;
        nv12_jpeg_init(&encoder->jpeg, 75);
    }
    return encoder;
}

void closeVideoEncoder(VideoEncoder* encoder) {
    free(encoder);
}

/* A 3x3 group covers exactly 2x2 output samples. Each corner contributes
 * four parts, its two neighbours two each and the centre one. For NV12,
 * keep the U and V channels of each chroma pair separate. */
static inline void shrinkPlane(const uint8_t* src, uint8_t* dst, unsigned width,
                               unsigned rows, unsigned channels) {
    for (unsigned y = 0; y < rows; y += 2) {
        const uint8_t* middle = src + CAPTURE_STRIDE_BYTES;
        for (unsigned x = 0; x < width; x += 2 * channels) {
            for (unsigned c = 0; c < channels; c++) {
                const unsigned base = x / 2 * 3 + c;
                const unsigned center = base + channels;
                for (unsigned j = 0; j < 2; j++) {
                    const uint8_t* edge = src + 2 * j * CAPTURE_STRIDE_BYTES;
                    const unsigned common = 2 * edge[center] + middle[center];
                    for (unsigned i = 0; i < 2; i++) {
                        const unsigned k = base + 2 * i * channels;
                        dst[j * width + x + i * channels + c] =
                            (4 * edge[k] + 2 * middle[k] + common + 4) / 9;
                    }
                }
            }
        }
        src += 3 * CAPTURE_STRIDE_BYTES;
        dst += 2 * width;
    }
}

static bool sameRows(const uint8_t* a, const uint8_t* b, unsigned rows) {
    for (unsigned i = 0; i < rows; i++) {
        const size_t offset = i * CAPTURE_STRIDE_BYTES;
        if (memcmp(a + offset, b + offset, SOURCE_WIDTH) != 0) {
            return false;
        }
    }
    return true;
}

static void write16(uint8_t* out, unsigned value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

/* Little endian: header size, optional JPEG header, then (tile index, size,
 * scan bytes) records. A restart resets the JPEG predictors between tiles,
 * so the PC can splice in unchanged scans without another lossy encode. */
static size_t encodeDelta(VideoEncoder* encoder, const uint8_t* nv12, const uint8_t* previous,
                          uint8_t* out, size_t capacity) {
    if (capacity < 2) {
        return 0;
    }
    const bool native = encoder->mode == DELTA_1080;
    const unsigned width = native ? SOURCE_WIDTH : TILE_WIDTH;
    const unsigned height = native ? CAPTURE_HEIGHT : VIDEO_HEIGHT;
    const unsigned step = native ? TILE_HEIGHT : SOURCE_HEIGHT;
    const unsigned tiles = COLUMNS * (native ? NATIVE_ROWS : VIDEO_HEIGHT / TILE_HEIGHT);
    size_t used = 2;
    if (!previous) {
        const size_t header = nv12_jpeg_write_header(&encoder->jpeg, width * COLUMNS, height,
                                                      width / 16, out + 2, capacity - 2);
        if (!header || header > UINT16_MAX) {
            return 0;
        }
        used += header;
    }
    write16(out, used - 2);
    for (unsigned i = 0; i < tiles; i++) {
        const unsigned x = i % COLUMNS * SOURCE_WIDTH;
        const unsigned row = i / COLUMNS * step;
        // The last 1080p interval has only eight visible rows. JPEG pads the rest.
        const unsigned rows = CAPTURE_HEIGHT - row < step ? CAPTURE_HEIGHT - row : step;
        const size_t luma = row * CAPTURE_STRIDE_BYTES + x;
        const size_t chroma = CAPTURE_Y_BYTES + row / 2 * CAPTURE_STRIDE_BYTES + x;
        if (previous && sameRows(nv12 + luma, previous + luma, rows) &&
            sameRows(nv12 + chroma, previous + chroma, rows / 2)) {
            continue;
        }
        if (capacity - used < 4) {
            return 0;
        }
        const uint8_t* y = nv12 + luma;
        const uint8_t* uv = nv12 + chroma;
        if (!native) {
            uint8_t* scaled = encoder->workspace;
            shrinkPlane(y, scaled, TILE_WIDTH, TILE_HEIGHT, 1);
            shrinkPlane(uv, scaled + TILE_WIDTH * TILE_HEIGHT, TILE_WIDTH, TILE_HEIGHT / 2, 2);
            y = scaled;
            uv = scaled + TILE_WIDTH * TILE_HEIGHT;
        }
        const unsigned stride = native ? CAPTURE_STRIDE_BYTES : TILE_WIDTH;
        const int restart = i + 1 == tiles ? -1 : (int)(i % 8);
        const size_t size = nv12_jpeg_encode_band(&encoder->jpeg, y, stride, uv, stride,
                                                  width, native ? rows : TILE_HEIGHT, 0, 1, restart,
                                                  out + used + 4, capacity - used - 4);
        if (!size || size > UINT16_MAX) {
            return 0;
        }
        write16(out + used, i);
        write16(out + used + 2, size);
        used += size + 4;
    }
    return used;
}

size_t encodeVideoFrame(VideoEncoder* encoder, const uint8_t* nv12, const uint8_t* previous,
                        uint8_t* out, size_t capacity) {
    if (encoder->mode != MJPEG_720) {
        return encodeDelta(encoder, nv12, previous, out, capacity);
    }
    uint8_t* y = encoder->workspace;
    uint8_t* uv = y + VIDEO_WIDTH * VIDEO_HEIGHT;
    shrinkPlane(nv12, y, VIDEO_WIDTH, VIDEO_HEIGHT, 1);
    shrinkPlane(nv12 + CAPTURE_Y_BYTES, uv, VIDEO_WIDTH, VIDEO_HEIGHT / 2, 2);
    return encode(&encoder->jpeg, y, uv, VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_WIDTH, out, capacity);
}
