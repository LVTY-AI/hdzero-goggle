#include "fmp4.h"

#include <string.h>

// Bounds-checked big-endian writer. Once an overflow happens all writes are no-ops.
typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t pos;
    bool overflow;
} w_t;

static void w_bytes(w_t *w, const void *p, size_t n) {
    if (w->overflow || n > w->cap - w->pos) {
        w->overflow = true;
        return;
    }
    memcpy(w->buf + w->pos, p, n);
    w->pos += n;
}

static void w_zero(w_t *w, size_t n) {
    while (n--)
        w_bytes(w, "", 1);
}

static void w_u8(w_t *w, uint32_t v) {
    uint8_t b = (uint8_t)v;
    w_bytes(w, &b, 1);
}

static void w_u16(w_t *w, uint32_t v) {
    w_u8(w, v >> 8);
    w_u8(w, v);
}

static void w_u32(w_t *w, uint32_t v) {
    w_u16(w, v >> 16);
    w_u16(w, v);
}

static void w_u64(w_t *w, uint64_t v) {
    w_u32(w, (uint32_t)(v >> 32));
    w_u32(w, (uint32_t)v);
}

static void w_patch32(w_t *w, size_t at, uint32_t v) {
    if (w->overflow)
        return;
    w->buf[at] = (uint8_t)(v >> 24);
    w->buf[at + 1] = (uint8_t)(v >> 16);
    w->buf[at + 2] = (uint8_t)(v >> 8);
    w->buf[at + 3] = (uint8_t)v;
}

// Start a box; returns the offset of its size field.
static size_t box_begin(w_t *w, const char *type) {
    size_t at = w->pos;
    w_u32(w, 0);
    w_bytes(w, type, 4);
    return at;
}

static void box_end(w_t *w, size_t at) {
    w_patch32(w, at, (uint32_t)(w->pos - at));
}

static size_t full_begin(w_t *w, const char *type, uint32_t version, uint32_t flags) {
    size_t at = box_begin(w, type);
    w_u32(w, (version << 24) | flags);
    return at;
}

static void w_matrix(w_t *w) {
    static const uint32_t m[9] = {0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000};
    for (int i = 0; i < 9; i++)
        w_u32(w, m[i]);
}

static void empty_table(w_t *w, const char *type) {
    size_t b = full_begin(w, type, 0, 0);
    if (type[2] == 's' && type[3] == 'z') // stsz: sample_size
        w_u32(w, 0);
    w_u32(w, 0); // entry/sample count
    box_end(w, b);
}

int fmp4_write_init(uint8_t *out, size_t cap, const uint8_t *sps, size_t sps_len, const uint8_t *pps,
                    size_t pps_len, int width, int height) {
    if (!sps || sps_len < 4 || !pps || pps_len < 1)
        return -1;
    w_t w = {out, cap, 0, false};
    size_t b, moov, trak, mdia, minf, stbl, avc1, avcc;

    b = box_begin(&w, "ftyp");
    w_bytes(&w, "isom", 4);
    w_u32(&w, 512);
    w_bytes(&w, "isomiso6avc1mp41", 16);
    box_end(&w, b);

    moov = box_begin(&w, "moov");

    b = full_begin(&w, "mvhd", 0, 0);
    w_u32(&w, 0); // creation
    w_u32(&w, 0); // modification
    w_u32(&w, FMP4_TIMESCALE);
    w_u32(&w, 0);          // duration
    w_u32(&w, 0x00010000); // rate
    w_u16(&w, 0x0100);     // volume
    w_zero(&w, 10);        // reserved
    w_matrix(&w);
    w_zero(&w, 24); // pre_defined
    w_u32(&w, 2);   // next_track_id
    box_end(&w, b);

    trak = box_begin(&w, "trak");

    b = full_begin(&w, "tkhd", 0, 3); // enabled | in movie
    w_u32(&w, 0);
    w_u32(&w, 0);
    w_u32(&w, 1); // track id
    w_u32(&w, 0); // reserved
    w_u32(&w, 0); // duration
    w_zero(&w, 8);
    w_u16(&w, 0); // layer
    w_u16(&w, 0); // alternate group
    w_u16(&w, 0); // volume (video)
    w_u16(&w, 0);
    w_matrix(&w);
    w_u32(&w, (uint32_t)width << 16);
    w_u32(&w, (uint32_t)height << 16);
    box_end(&w, b);

    mdia = box_begin(&w, "mdia");

    b = full_begin(&w, "mdhd", 0, 0);
    w_u32(&w, 0);
    w_u32(&w, 0);
    w_u32(&w, FMP4_TIMESCALE);
    w_u32(&w, 0);
    w_u16(&w, 0x55c4); // language "und"
    w_u16(&w, 0);
    box_end(&w, b);

    b = full_begin(&w, "hdlr", 0, 0);
    w_u32(&w, 0);
    w_bytes(&w, "vide", 4);
    w_zero(&w, 12);
    w_bytes(&w, "VideoHandler\0", 13);
    box_end(&w, b);

    minf = box_begin(&w, "minf");

    b = full_begin(&w, "vmhd", 0, 1);
    w_u16(&w, 0); // graphicsmode
    w_zero(&w, 6); // opcolor
    box_end(&w, b);

    b = box_begin(&w, "dinf");
    size_t dref = full_begin(&w, "dref", 0, 0);
    w_u32(&w, 1);
    size_t url = full_begin(&w, "url ", 0, 1); // self-contained
    box_end(&w, url);
    box_end(&w, dref);
    box_end(&w, b);

    stbl = box_begin(&w, "stbl");

    b = full_begin(&w, "stsd", 0, 0);
    w_u32(&w, 1);
    avc1 = box_begin(&w, "avc1");
    w_zero(&w, 6);
    w_u16(&w, 1); // data reference index
    w_zero(&w, 16); // pre_defined/reserved
    w_u16(&w, (uint32_t)width);
    w_u16(&w, (uint32_t)height);
    w_u32(&w, 0x00480000); // 72 dpi
    w_u32(&w, 0x00480000);
    w_u32(&w, 0);
    w_u16(&w, 1);   // frame count
    w_zero(&w, 32); // compressor name
    w_u16(&w, 0x18);
    w_u16(&w, 0xffff);
    avcc = box_begin(&w, "avcC");
    w_u8(&w, 1);
    w_u8(&w, sps[1]);
    w_u8(&w, sps[2]);
    w_u8(&w, sps[3]);
    w_u8(&w, 0xff); // reserved | lengthSizeMinusOne = 3
    w_u8(&w, 0xe1); // reserved | 1 SPS
    w_u16(&w, (uint32_t)sps_len);
    w_bytes(&w, sps, sps_len);
    w_u8(&w, 1); // 1 PPS
    w_u16(&w, (uint32_t)pps_len);
    w_bytes(&w, pps, pps_len);
    // High-profile extension (ISO/IEC 14496-15). Values are fixed on purpose: the goggle
    // encoder is 4:2:0 8-bit only: chroma_format_idc=1, luma/chroma bit depth 8, no SPS ext.
    if (sps[1] == 100 || sps[1] == 110 || sps[1] == 122 || sps[1] == 144) {
        w_u8(&w, 0xfd);
        w_u8(&w, 0xf8);
        w_u8(&w, 0xf8);
        w_u8(&w, 0x00);
    }
    box_end(&w, avcc);
    box_end(&w, avc1);
    box_end(&w, b);

    empty_table(&w, "stts");
    empty_table(&w, "stsc");
    empty_table(&w, "stsz");
    empty_table(&w, "stco");

    box_end(&w, stbl);
    box_end(&w, minf);
    box_end(&w, mdia);
    box_end(&w, trak);

    b = box_begin(&w, "mvex");
    size_t trex = full_begin(&w, "trex", 0, 0);
    w_u32(&w, 1); // track id
    w_u32(&w, 1); // default sample description index
    w_u32(&w, 0);
    w_u32(&w, 0);
    w_u32(&w, 0);
    box_end(&w, trex);
    box_end(&w, b);

    box_end(&w, moov);

    return w.overflow ? -1 : (int)w.pos;
}

static bool is_slice(int t) {
    return t == 1 || t == 5;
}

bool fmp4_is_keyframe(const h264_nal_t *nals, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (nals[i].len > 0 && h264_nal_type(&nals[i]) == 5)
            return true;
    return false;
}

int fmp4_write_fragment(uint8_t *out, size_t cap, uint32_t seq, uint64_t decode_time, uint32_t duration,
                        const h264_nal_t *nals, size_t n) {
    bool have_slice = false;
    size_t payload = 0;
    for (size_t i = 0; i < n; i++) {
        if (nals[i].len == 0)
            continue;
        int t = h264_nal_type(&nals[i]);
        if (is_slice(t))
            have_slice = true;
        if (t == 7 || t == 8 || t == 9)
            continue;
        payload += 4 + nals[i].len;
    }
    if (!have_slice)
        return 0;

    w_t w = {out, cap, 0, false};
    size_t moof = box_begin(&w, "moof");

    size_t b = full_begin(&w, "mfhd", 0, 0);
    w_u32(&w, seq);
    box_end(&w, b);

    size_t traf = box_begin(&w, "traf");

    b = full_begin(&w, "tfhd", 0, 0x020000); // default-base-is-moof
    w_u32(&w, 1);
    box_end(&w, b);

    b = full_begin(&w, "tfdt", 1, 0);
    w_u64(&w, decode_time);
    box_end(&w, b);

    b = full_begin(&w, "trun", 0, 0x000701);
    w_u32(&w, 1); // sample count
    size_t off_at = w.pos;
    w_u32(&w, 0); // data_offset, patched below
    w_u32(&w, duration);
    w_u32(&w, (uint32_t)payload);
    w_u32(&w, fmp4_is_keyframe(nals, n) ? 0x02000000 : 0x01010000);
    box_end(&w, b);

    box_end(&w, traf);
    box_end(&w, moof);
    w_patch32(&w, off_at, (uint32_t)(w.pos - moof + 8));

    size_t mdat = box_begin(&w, "mdat");
    for (size_t i = 0; i < n; i++) {
        if (nals[i].len == 0)
            continue;
        int t = h264_nal_type(&nals[i]);
        if (t == 7 || t == 8 || t == 9)
            continue;
        w_u32(&w, (uint32_t)nals[i].len);
        w_bytes(&w, nals[i].data, nals[i].len);
    }
    box_end(&w, mdat);

    return w.overflow ? -1 : (int)w.pos;
}
