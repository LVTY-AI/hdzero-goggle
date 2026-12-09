#include <stdlib.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "annexb.h"
#include "fmp4.h"

// Unlike CHECK(), stays active under -DNDEBUG and never wraps side effects.
#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

// Returns true if the avcC box in init ends with the High-profile extension.
static bool avcc_has_ext(const uint8_t *init, size_t len) {
    for (size_t i = 4; i + 8 <= len; i++) {
        if (memcmp(init + i, "avcC", 4) == 0) {
            size_t sz = rd32(init + i - 4);
            const uint8_t *e = init + i - 4 + sz - 4;
            return e[0] == 0xfd && e[1] == 0xf8 && e[2] == 0xf8 && e[3] == 0x00;
        }
    }
    CHECK(0 && "avcC not found");
    return false;
}

// Verify moof/mdat field values of one fragment (fixed layout, see fmp4.c).
static void check_fragment(const uint8_t *f, size_t flen, bool key) {
    uint32_t moof_sz = rd32(f);
    CHECK(memcmp(f + 32 + 4, "tfhd", 4) == 0);
    CHECK((rd32(f + 32 + 8) & 0xffffff) == 0x020000);
    CHECK(memcmp(f + 68 + 4, "trun", 4) == 0);
    CHECK((rd32(f + 68 + 8) & 0xffffff) == 0x000701);
    CHECK(rd32(f + 68 + 16) == moof_sz + 8); // data_offset
    CHECK(moof_sz + 4 + 4 <= flen && memcmp(f + moof_sz + 4, "mdat", 4) == 0);
    uint32_t mdat_sz = rd32(f + moof_sz);
    CHECK(mdat_sz == flen - moof_sz);
    CHECK(rd32(f + 68 + 24) == mdat_sz - 8); // sample_size
    CHECK(rd32(f + 68 + 28) == (key ? 0x02000000u : 0x01010000u));
}

#define MAX_NALS 4096
#define MAX_AUS 256

typedef struct {
    size_t first; // index of first NAL in the NAL array
    size_t count;
} au_t;

// Group NALs into access units: close the AU after each slice NAL (type 1/5).
static size_t group_aus(const h264_nal_t *nals, size_t n, au_t *aus) {
    size_t count = 0, start = 0;
    for (size_t i = 0; i < n; i++) {
        if (nals[i].len == 0)
            continue;
        int t = h264_nal_type(&nals[i]);
        if (t == 1 || t == 5) {
            CHECK(count < MAX_AUS);
            aus[count].first = start;
            aus[count].count = i + 1 - start;
            count++;
            start = i + 1;
        }
    }
    return count;
}

static int run_one(const char *in, const char *out, int exp_w, int exp_h, size_t exp_frames) {
    static h264_nal_t nals[MAX_NALS];
    static au_t aus[MAX_AUS];
    static uint8_t init[4096];
    static uint8_t frag[1 << 20];

    size_t len;
    uint8_t *buf = read_file(in, &len);
    CHECK(buf);
    size_t n = annexb_split(buf, len, nals, MAX_NALS);

    h264_nal_t sps = {0}, pps = {0};
    for (size_t i = 0; i < n; i++) {
        if (nals[i].len == 0)
            continue;
        int t = h264_nal_type(&nals[i]);
        if (t == 7 && !sps.data)
            sps = nals[i];
        if (t == 8 && !pps.data)
            pps = nals[i];
    }
    CHECK(sps.data && pps.data);

    h264_sps_info_t info;
    int prc = h264_parse_sps(sps.data, sps.len, &info);
    CHECK(prc == 0);
    CHECK(info.width == exp_w && info.height == exp_h);

    // cap too small
    int crc = fmp4_write_init(init, 16, sps.data, sps.len, pps.data, pps.len, info.width, info.height);
    CHECK(crc == -1);
    int ilen = fmp4_write_init(init, sizeof(init), sps.data, sps.len, pps.data, pps.len, info.width, info.height);
    CHECK(ilen > 0);
    CHECK(avcc_has_ext(init, (size_t)ilen) == (exp_w == 1920)); // High yes, Main no
    CHECK(memcmp(init + 4, "ftyp", 4) == 0);

    size_t naus = group_aus(nals, n, aus);
    CHECK(naus == exp_frames);

    // no slice NAL -> 0
    int zrc = fmp4_write_fragment(frag, sizeof(frag), 1, 0, 3000, &sps, 1);
    CHECK(zrc == 0);

    // keyframe detection
    CHECK(fmp4_is_keyframe(&nals[aus[0].first], aus[0].count));
    CHECK(!fmp4_is_keyframe(&nals[aus[1].first], aus[1].count));

    // cap too small for a real fragment
    int src = fmp4_write_fragment(frag, 16, 1, 0, 3000, &nals[aus[0].first], aus[0].count);
    CHECK(src == -1);

    FILE *f = fopen(out, "wb");
    CHECK(f);
    size_t wr = fwrite(init, 1, (size_t)ilen, f);
    CHECK(wr == (size_t)ilen);
    for (size_t i = 0; i < naus; i++) {
        int flen = fmp4_write_fragment(frag, sizeof(frag), (uint32_t)(i + 1), (uint64_t)i * 3000, 3000,
                                       &nals[aus[i].first], aus[i].count);
        CHECK(flen > 8);
        CHECK(memcmp(frag + 4, "moof", 4) == 0);
        if (i < 2)
            check_fragment(frag, (size_t)flen, i == 0);
        wr = fwrite(frag, 1, (size_t)flen, f);
        CHECK(wr == (size_t)flen);
    }
    fclose(f);
    free(buf);
    return 0;
}

int main(void) {
    run_one("fixtures/720p30.h264", "out_720p.mp4", 1280, 720, 60);
    run_one("fixtures/1080p30.h264", "out_1080p.mp4", 1920, 1080, 30);
    printf("PASS test_fmp4\n");
    return 0;
}
