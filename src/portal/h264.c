#include "h264.h"

#include <stdio.h>
#include <string.h>

#define SPS_MAX 256

typedef struct {
    const uint8_t *buf;
    size_t nbits;
    size_t pos;
    int err;
} bits_t;

static uint32_t get_bit(bits_t *b) {
    if (b->pos >= b->nbits) {
        b->err = 1;
        return 0;
    }
    uint32_t v = (b->buf[b->pos >> 3] >> (7 - (b->pos & 7))) & 1;
    b->pos++;
    return v;
}

static uint32_t get_bits(bits_t *b, int n) {
    uint32_t v = 0;
    while (n-- > 0)
        v = (v << 1) | get_bit(b);
    return v;
}

static uint32_t get_ue(bits_t *b) {
    int zeros = 0;
    while (!get_bit(b)) {
        if (b->err || ++zeros > 31) {
            b->err = 1;
            return 0;
        }
    }
    if (zeros == 0)
        return 0;
    return ((1u << zeros) - 1) + get_bits(b, zeros);
}

static int32_t get_se(bits_t *b) {
    uint32_t k = get_ue(b);
    return (k & 1) ? (int32_t)((k + 1) >> 1) : -(int32_t)(k >> 1);
}

static void skip_scaling_list(bits_t *b, int size) {
    int last = 8, next = 8;
    for (int j = 0; j < size && !b->err; j++) {
        if (next != 0) {
            next = (last + get_se(b) + 256) % 256;
        }
        last = next ? next : last;
    }
}

int h264_parse_sps(const uint8_t *sps, size_t len, h264_sps_info_t *out) {
    if (!sps || !out || len < 4 || (sps[0] & 0x1f) != 7)
        return -1;

    // Strip emulation prevention bytes (00 00 03) from the payload.
    uint8_t rbsp[SPS_MAX];
    size_t n = 0;
    int zeros = 0;
    for (size_t i = 1; i < len; i++) {
        if (zeros >= 2 && sps[i] == 3) {
            zeros = 0;
            continue;
        }
        if (n >= sizeof(rbsp))
            return -1;
        rbsp[n++] = sps[i];
        zeros = (sps[i] == 0) ? zeros + 1 : 0;
    }
    if (n < 3)
        return -1;

    bits_t b = {rbsp, n * 8, 0, 0};
    int profile = (int)get_bits(&b, 8);
    get_bits(&b, 16); // constraint flags + level_idc (already in codec string)
    get_ue(&b);       // seq_parameter_set_id

    int chroma_format_idc = 1;
    int separate_colour_plane = 0;
    switch (profile) {
    case 100: case 110: case 122: case 244: case 44: case 83: case 86:
    case 118: case 128: case 138: case 139: case 134: case 135:
        chroma_format_idc = (int)get_ue(&b);
        if (chroma_format_idc > 3)
            return -1;
        if (chroma_format_idc == 3)
            separate_colour_plane = (int)get_bit(&b);
        get_ue(&b); // bit_depth_luma_minus8
        get_ue(&b); // bit_depth_chroma_minus8
        get_bit(&b); // qpprime_y_zero_transform_bypass_flag
        if (get_bit(&b)) { // seq_scaling_matrix_present_flag
            int lists = (chroma_format_idc != 3) ? 8 : 12;
            for (int i = 0; i < lists && !b.err; i++) {
                if (get_bit(&b))
                    skip_scaling_list(&b, i < 6 ? 16 : 64);
            }
        }
        break;
    default:
        break;
    }

    get_ue(&b); // log2_max_frame_num_minus4
    uint32_t poc_type = get_ue(&b);
    if (poc_type == 0) {
        get_ue(&b); // log2_max_pic_order_cnt_lsb_minus4
    } else if (poc_type == 1) {
        get_bit(&b); // delta_pic_order_always_zero_flag
        get_se(&b);  // offset_for_non_ref_pic
        get_se(&b);  // offset_for_top_to_bottom_field
        uint32_t cycle = get_ue(&b);
        if (cycle > 255)
            return -1;
        for (uint32_t i = 0; i < cycle && !b.err; i++)
            get_se(&b);
    } else if (poc_type != 2) {
        return -1;
    }

    get_ue(&b);  // max_num_ref_frames
    get_bit(&b); // gaps_in_frame_num_value_allowed_flag
    uint32_t mbs_w = get_ue(&b) + 1;
    uint32_t map_h = get_ue(&b) + 1;
    int frame_mbs_only = (int)get_bit(&b);
    if (!frame_mbs_only)
        get_bit(&b); // mb_adaptive_frame_field_flag
    get_bit(&b);     // direct_8x8_inference_flag

    uint32_t crop_l = 0, crop_r = 0, crop_t = 0, crop_b = 0;
    if (get_bit(&b)) { // frame_cropping_flag
        crop_l = get_ue(&b);
        crop_r = get_ue(&b);
        crop_t = get_ue(&b);
        crop_b = get_ue(&b);
    }
    if (b.err)
        return -1;

    uint32_t sub_w = 1, sub_h = 1; // chroma_format_idc 0 or 3
    if (chroma_format_idc == 1) {
        sub_w = 2;
        sub_h = 2;
    } else if (chroma_format_idc == 2) {
        sub_w = 2;
    }
    if (separate_colour_plane)
        sub_w = sub_h = 1;
    uint32_t unit_x = sub_w;
    uint32_t unit_y = sub_h * (uint32_t)(2 - frame_mbs_only);

    if (mbs_w > 1000 || map_h > 1000)
        return -1;
    uint32_t w = mbs_w * 16;
    uint32_t h = map_h * 16 * (uint32_t)(2 - frame_mbs_only);
    uint32_t cw = (crop_l + crop_r) * unit_x;
    uint32_t ch = (crop_t + crop_b) * unit_y;
    if (cw >= w || ch >= h)
        return -1;

    out->width = (int)(w - cw);
    out->height = (int)(h - ch);
    snprintf(out->codec, sizeof(out->codec), "avc1.%02x%02x%02x", sps[1], sps[2], sps[3]);
    return 0;
}
