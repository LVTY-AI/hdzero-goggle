// Test-only helpers: Annex-B splitter and file reader.
#ifndef TEST_ANNEXB_H
#define TEST_ANNEXB_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "h264.h"

// Split an Annex-B buffer into NALs (start codes stripped). Returns count.
static inline size_t annexb_split(const uint8_t *buf, size_t len, h264_nal_t *nals, size_t max) {
    size_t count = 0, i = 0, start = 0;
    int have = 0;
    while (i + 3 <= len) {
        if (buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 1) {
            if (have && count < max) {
                size_t end = i;
                while (end > start && buf[end - 1] == 0) // 4-byte start code / trailing zeros
                    end--;
                nals[count].data = buf + start;
                nals[count].len = end - start;
                count++;
            }
            start = i + 3;
            have = 1;
            i += 3;
        } else {
            i++;
        }
    }
    if (have && count < max && len > start) {
        nals[count].data = buf + start;
        nals[count].len = len - start;
        count++;
    }
    return count;
}

// Read whole file into malloc'd buffer; NULL on error. Caller frees.
static inline uint8_t *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    uint8_t *p = malloc(sz ? (size_t)sz : 1);
    if (p && fread(p, 1, (size_t)sz, f) != (size_t)sz) {
        free(p);
        p = NULL;
    }
    fclose(f);
    if (p)
        *len = (size_t)sz;
    return p;
}

#endif
