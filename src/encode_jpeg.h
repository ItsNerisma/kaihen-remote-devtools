#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAPTURE_WIDTH 1920u
#define CAPTURE_HEIGHT 1080u
// GSV pads each NV12 row to 256 bytes. Both plane heights are multiples of four.
#define CAPTURE_STRIDE_BYTES 2048u
#define CAPTURE_Y_BYTES (CAPTURE_STRIDE_BYTES * CAPTURE_HEIGHT)
#define CAPTURE_NV12_BYTES (CAPTURE_Y_BYTES + CAPTURE_Y_BYTES / 2)

/* Returns the complete JPEG size, or zero if either buffer is too small. */
size_t encodeScreenshot(const uint8_t* nv12, size_t bytes, uint8_t* out, size_t capacity);

typedef struct VideoEncoder VideoEncoder;
typedef enum { MJPEG_720, DELTA_720, DELTA_1080 } VideoMode;
VideoEncoder* openVideoEncoder(VideoMode mode);
void closeVideoEncoder(VideoEncoder* encoder);

/* Delta mode needs the previous NV12 buffer to remain intact until this call
 * returns. Pass NULL for the first frame or a full refresh. Returns zero on
 * failure. A successful unchanged frame still has a two-byte payload. */
size_t encodeVideoFrame(VideoEncoder* encoder, const uint8_t* nv12, const uint8_t* previous,
                        uint8_t* out, size_t capacity);
