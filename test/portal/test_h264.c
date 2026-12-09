#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "annexb.h"

static h264_nal_t find_sps(const uint8_t *buf, size_t len) {
    static h264_nal_t nals[512];
    size_t n = annexb_split(buf, len, nals, 512);
    for (size_t i = 0; i < n; i++)
        if (h264_nal_type(&nals[i]) == 7)
            return nals[i];
    assert(!"no SPS found");
    return nals[0];
}

int main(void) {
    size_t len720, len1080;
    uint8_t *b720 = read_file("fixtures/720p30.h264", &len720);
    uint8_t *b1080 = read_file("fixtures/1080p30.h264", &len1080);
    assert(b720 && b1080);

    h264_nal_t sps720 = find_sps(b720, len720);
    h264_nal_t sps1080 = find_sps(b1080, len1080);
    h264_sps_info_t i;

    assert(h264_parse_sps(sps720.data, sps720.len, &i) == 0);
    assert(i.width == 1280 && i.height == 720);
    assert(strcmp(i.codec, "avc1.4d401f") == 0);

    // 1088 -> 1080 via frame cropping; high profile chroma/scaling fields
    assert(h264_parse_sps(sps1080.data, sps1080.len, &i) == 0);
    assert(i.width == 1920 && i.height == 1080);
    assert(strcmp(i.codec, "avc1.640028") == 0);

    // truncated
    assert(h264_parse_sps(sps720.data, 3, &i) == -1);
    assert(h264_parse_sps(sps720.data, 8, &i) == -1);
    // wrong NAL type
    uint8_t bad[16];
    memcpy(bad, sps720.data, sps720.len < 16 ? sps720.len : 16);
    bad[0] = 0x68;
    assert(h264_parse_sps(bad, sizeof(bad), &i) == -1);

    free(b720);
    free(b1080);
    printf("PASS test_h264\n");
    return 0;
}
