#ifndef PORTAL_FMP4_H
#define PORTAL_FMP4_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "h264.h"

#define FMP4_TIMESCALE 90000

// Write ftyp+moov for a single H.264 video track.
// sps/pps include their NAL header byte. Returns bytes written, -1 if cap too small.
int fmp4_write_init(uint8_t *out, size_t cap, const uint8_t *sps, size_t sps_len, const uint8_t *pps,
                    size_t pps_len, int width, int height);

// Write moof+mdat holding one access unit (one sample). SPS/PPS/AUD NALs are dropped.
// Returns bytes written, 0 if no slice NAL (type 1/5) is present, -1 if cap too small.
int fmp4_write_fragment(uint8_t *out, size_t cap, uint32_t seq, uint64_t decode_time, uint32_t duration,
                        const h264_nal_t *nals, size_t n);

// True if any NAL is an IDR slice (type 5).
bool fmp4_is_keyframe(const h264_nal_t *nals, size_t n);

#endif
