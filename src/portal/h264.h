#ifndef PORTAL_H264_H
#define PORTAL_H264_H

#include <stddef.h>
#include <stdint.h>

// A NAL unit without start code; data[0] is the NAL header byte.
typedef struct {
    const uint8_t *data;
    size_t len;
} h264_nal_t;

static inline int h264_nal_type(const h264_nal_t *n) {
    return n->data[0] & 0x1f;
}

typedef struct {
    int width;
    int height;
    char codec[16]; // e.g. "avc1.4d401f"
} h264_sps_info_t;

// Parse an SPS NAL (including its header byte).
// Returns 0 on success, -1 if malformed/truncated.
int h264_parse_sps(const uint8_t *sps, size_t len, h264_sps_info_t *out);

#endif
