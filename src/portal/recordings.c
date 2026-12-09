#ifndef _GNU_SOURCE
#define _GNU_SOURCE // the goggle build already passes -D_GNU_SOURCE
#endif
#include "recordings.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define NAME_LIMIT (REC_NAME_MAX - 1) /* 63 */

/* ---- name handling ------------------------------------------------------ */

bool rec_name_valid(const char *name) {
    if (!name) return false;
    size_t n = strlen(name);
    if (n < 1 || n > NAME_LIMIT || name[0] == '.') return false;
    const char *dot = NULL;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-';
        if (!ok) return false;
        if (c == '.') dot = name + i;
    }
    if (!dot || dot == name || dot[1] == 0) return false;
    return strcasecmp(dot, ".mp4") == 0 || strcasecmp(dot, ".ts") == 0;
}

static bool has_hot_prefix(const char *name) {
    return strncmp(name, REC_HOT_PREFIX, strlen(REC_HOT_PREFIX)) == 0;
}

/* <name without extension>.jpg ; name must be valid. */
static bool thumb_name(const char *name, char *out, size_t cap) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    size_t base = (size_t)(dot - name);
    if (base + 5 > cap) return false;
    memcpy(out, name, base);
    memcpy(out + base, ".jpg", 5);
    return true;
}

/* <name without extension>.preview ; the recorder writes it beside the clip. */
bool rec_preview_name(const char *name, char *out, size_t cap) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    size_t base = (size_t)(dot - name);
    if (base + 9 > cap) return false;
    memcpy(out, name, base);
    memcpy(out + base, ".preview", 9);
    return true;
}

static bool star_name(const char *name, char *out, size_t cap) {
    int n = snprintf(out, cap, "%s%s", name, REC_STAR_SUFFIX);
    return n > 0 && (size_t)n < cap;
}

static bool join(char *out, size_t cap, const char *dir, const char *name) {
    int n = snprintf(out, cap, "%s/%s", dir, name);
    return n > 0 && (size_t)n < cap;
}

/* lstat a regular file (not a symlink) at dir/name. */
static bool is_regular(const char *dir, const char *name, struct stat *st) {
    char p[PATH_MAX];
    struct stat tmp;
    if (!join(p, sizeof p, dir, name)) return false;
    if (lstat(p, st ? st : &tmp) != 0) return false;
    return S_ISREG((st ? st : &tmp)->st_mode);
}

static bool path_exists(const char *dir, const char *name) {
    char p[PATH_MAX];
    struct stat st;
    if (!join(p, sizeof p, dir, name)) return true; /* be conservative */
    return lstat(p, &st) == 0;
}

/* ---- stars -------------------------------------------------------------- */

int rec_parse_stars(const char *text, size_t len, int *secs, int max) {
    int count = 0;
    size_t i = 0;
    while (i < len && count < max) {
        size_t end = i;
        while (end < len && text[end] != '\n') end++;
        const char *l = text + i;
        size_t n = end - i;
        i = end + 1;
        while (n && l[n - 1] == '\r') n--;
        /* "<digits>:<2 digits> star" */
        size_t p = 0;
        unsigned min = 0;
        size_t md = 0;
        while (p < n && l[p] >= '0' && l[p] <= '9' && md < 6) {
            min = min * 10 + (unsigned)(l[p] - '0');
            p++;
            md++;
        }
        if (md == 0 || p >= n || l[p] != ':') continue;
        p++;
        if (p + 2 > n || l[p] < '0' || l[p] > '9' || l[p + 1] < '0' || l[p + 1] > '9') continue;
        unsigned sec = (unsigned)((l[p] - '0') * 10 + (l[p + 1] - '0'));
        p += 2;
        if (sec >= 60) continue;
        if (n - p != 5 || memcmp(l + p, " star", 5) != 0) continue;
        secs[count++] = (int)(min * 60 + sec);
    }
    return count;
}

/* ---- current clip ------------------------------------------------------- */

void rec_current(const char *dir, const char *now_path, rec_current_t *cur) {
    memset(cur, 0, sizeof *cur);
    if (!dir || !now_path) return;
    int fd = open(now_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    char buf[PATH_MAX + 2];
    ssize_t r = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (r < 0) r = 0;
    buf[r] = 0;
    char *nl = strchr(buf, '\n');
    if (nl) *nl = 0;
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '\r' || buf[n - 1] == ' ' || buf[n - 1] == '\t')) buf[--n] = 0;
    char *s = buf;
    while (*s == ' ' || *s == '\t') s++;
    const char *base = strrchr(s, '/');
    base = base ? base + 1 : s;
    if (*base && strlen(base) < REC_NAME_MAX) strcpy(cur->named, base);

    /* The recorder does not refresh the file on segment rollover: newest mtime wins. */
    DIR *d = opendir(dir);
    if (!d) return;
    struct stat best;
    memset(&best, 0, sizeof best);
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!rec_name_valid(e->d_name)) continue;
        struct stat st;
        if (!is_regular(dir, e->d_name, &st)) continue;
        bool better = cur->newest[0] == 0 || st.st_mtim.tv_sec > best.st_mtim.tv_sec ||
                      (st.st_mtim.tv_sec == best.st_mtim.tv_sec &&
                       (st.st_mtim.tv_nsec > best.st_mtim.tv_nsec ||
                        (st.st_mtim.tv_nsec == best.st_mtim.tv_nsec &&
                         strcmp(e->d_name, cur->newest) > 0)));
        if (better) {
            best = st;
            strcpy(cur->newest, e->d_name);
        }
    }
    closedir(d);
}

bool rec_is_current(const rec_current_t *cur, const char *name) {
    if (!cur || !name || !*name) return false;
    return (cur->named[0] && strcmp(cur->named, name) == 0) ||
           (cur->newest[0] && strcmp(cur->newest, name) == 0);
}

/* ---- listing ------------------------------------------------------------ */

typedef struct {
    char name[REC_NAME_MAX];
    uint64_t size;
    int64_t mtime;
    long long seq;
} entry_t;

/* Recorder sequence number: first digit run after an optional hot_ prefix
 * (hdz_0012-Race.mp4 -> 12). -1 when the name has none. */
static long long entry_seq(const char *name) {
    if (has_hot_prefix(name)) name += strlen(REC_HOT_PREFIX);
    while (*name && (*name < '0' || *name > '9')) name++;
    if (!*name) return -1;
    long long v = 0;
    for (; *name >= '0' && *name <= '9'; name++) {
        if (v < 1000000000000LL) v = v * 10 + (*name - '0');
    }
    return v;
}

/* Newest first. The recorder number gives creation order even when the goggle
 * clock is wrong, so it wins over mtime; hot_ clips are not pinned. */
static int entry_cmp(const void *a, const void *b) {
    const entry_t *x = a, *y = b;
    if (x->seq != y->seq) return x->seq > y->seq ? -1 : 1;
    if (x->mtime != y->mtime) return x->mtime > y->mtime ? -1 : 1;
    return strcmp(y->name, x->name);
}

typedef struct {
    char *p;
    size_t len, cap;
    bool fail;
} sb_t;

static void sb_add(sb_t *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sb_add(sb_t *s, const char *fmt, ...) {
    if (s->fail) return;
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(s->p + s->len, s->cap - s->len, fmt, ap);
        va_end(ap);
        if (n < 0) {
            s->fail = true;
            return;
        }
        if ((size_t)n < s->cap - s->len) {
            s->len += (size_t)n;
            return;
        }
        size_t nc = s->cap * 2 + (size_t)n + 1;
        char *np = realloc(s->p, nc);
        if (!np) {
            s->fail = true;
            return;
        }
        s->p = np;
        s->cap = nc;
    }
}

rec_status_t rec_list_json(const char *dir, const rec_current_t *cur, char **json, size_t *len) {
    DIR *d = opendir(dir);
    entry_t *v = NULL;
    size_t n = 0, cap = 0;
    const char *vfs_path = dir;
    char anc[PATH_MAX];
    if (!d) {
        /* Missing rec dir: a freshly formatted card has no DCIM/100HDZRO yet. If the nearest
         * existing ancestor lives on another device than "/", it is a mounted card with no
         * folder yet (empty list); otherwise there is no card. */
        if (strlen(dir) >= sizeof anc) return REC_NO_DIR;
        strcpy(anc, dir);
        struct stat as, rs;
        for (;;) {
            if (stat(anc, &as) == 0) break;
            char *sl = strrchr(anc, '/');
            if (!sl) return REC_NO_DIR;
            if (sl == anc) {
                if (anc[1] == 0) return REC_NO_DIR;
                anc[1] = 0;
            } else {
                *sl = 0;
            }
        }
        if (stat("/", &rs) != 0 || as.st_dev == rs.st_dev) return REC_NO_DIR;
        vfs_path = anc;
    }
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (!rec_name_valid(e->d_name)) continue;
        struct stat st;
        if (!is_regular(dir, e->d_name, &st)) continue;
        if (n == cap) {
            size_t nc = cap ? cap * 2 : 32;
            entry_t *nv = realloc(v, nc * sizeof *v);
            if (!nv) {
                free(v);
                closedir(d);
                return REC_IO;
            }
            v = nv;
            cap = nc;
        }
        strcpy(v[n].name, e->d_name);
        v[n].size = (uint64_t)st.st_size;
        v[n].mtime = (int64_t)st.st_mtim.tv_sec;
        v[n].seq = entry_seq(e->d_name);
        n++;
    }
    if (d) closedir(d);
    if (n > 1) qsort(v, n, sizeof *v, entry_cmp);

    struct statvfs sv;
    uint64_t freeb = 0, totalb = 0;
    if (statvfs(vfs_path, &sv) == 0) {
        freeb = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
        totalb = (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize;
    }

    sb_t s = {malloc(1024), 0, 1024, false};
    if (!s.p) {
        free(v);
        return REC_IO;
    }
    sb_add(&s, "{\"storage\":{\"free_bytes\":%llu,\"total_bytes\":%llu},\"recordings\":[",
           (unsigned long long)freeb, (unsigned long long)totalb);
    for (size_t i = 0; i < n; i++) {
        const entry_t *en = &v[i];
        const char *dot = strrchr(en->name, '.');
        char tn[REC_NAME_MAX + 8], sn[REC_NAME_MAX + 16];
        bool has_thumb = thumb_name(en->name, tn, sizeof tn) && is_regular(dir, tn, NULL);
        char pn[REC_NAME_MAX + 12];
        bool has_preview = rec_preview_name(en->name, pn, sizeof pn) && is_regular(dir, pn, NULL);
        int stars[REC_MAX_STARS];
        int ns = 0;
        if (star_name(en->name, sn, sizeof sn)) {
            char p[PATH_MAX];
            if (join(p, sizeof p, dir, sn)) {
                int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
                if (fd >= 0) {
                    struct stat st;
                    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
                        char buf[4096];
                        ssize_t r = read(fd, buf, sizeof buf);
                        if (r > 0) ns = rec_parse_stars(buf, (size_t)r, stars, REC_MAX_STARS);
                    }
                    close(fd);
                }
            }
        }
        sb_add(&s,
               "%s{\"file\":\"%s\",\"ext\":\"%s\",\"size\":%llu,\"mtime\":%lld,\"hot\":%s,"
               "\"stars\":[",
               i ? "," : "", en->name, dot + 1, (unsigned long long)en->size,
               (long long)en->mtime, has_hot_prefix(en->name) ? "true" : "false");
        for (int k = 0; k < ns; k++) sb_add(&s, "%s%d", k ? "," : "", stars[k]);
        sb_add(&s, "],\"has_thumb\":%s,\"preview\":%s,\"recording\":%s}",
               has_thumb ? "true" : "false", has_preview ? "true" : "false",
               rec_is_current(cur, en->name) ? "true" : "false");
    }
    sb_add(&s, "]}");
    free(v);
    if (s.fail) {
        free(s.p);
        return REC_IO;
    }
    *json = s.p;
    *len = s.len;
    return REC_OK;
}

/* ---- mutation ----------------------------------------------------------- */

rec_status_t rec_delete(const char *dir, const char *name, const rec_current_t *cur) {
    if (!rec_name_valid(name)) return REC_NOT_FOUND;
    if (!is_regular(dir, name, NULL)) return REC_NOT_FOUND;
    if (rec_is_current(cur, name)) return REC_BUSY;
    char tn[REC_NAME_MAX + 8], sn[REC_NAME_MAX + 16], pn[REC_NAME_MAX + 12], p[PATH_MAX];
    if (!join(p, sizeof p, dir, name) || unlink(p) != 0) return REC_IO;
    if (rec_preview_name(name, pn, sizeof pn) && join(p, sizeof p, dir, pn)) unlink(p);
    if (thumb_name(name, tn, sizeof tn) && join(p, sizeof p, dir, tn)) unlink(p);
    if (star_name(name, sn, sizeof sn) && join(p, sizeof p, dir, sn)) unlink(p);
    return REC_OK;
}

static bool rename_in(const char *dir, const char *from, const char *to) {
    char a[PATH_MAX], b[PATH_MAX];
    if (!join(a, sizeof a, dir, from) || !join(b, sizeof b, dir, to)) return false;
    return rename(a, b) == 0;
}

rec_status_t rec_set_hot(const char *dir, const char *name, bool hot, const rec_current_t *cur,
                         char *new_name, size_t cap) {
    if (!rec_name_valid(name) || cap < REC_NAME_MAX) return REC_NOT_FOUND;
    if (!is_regular(dir, name, NULL)) return REC_NOT_FOUND;
    if (rec_is_current(cur, name)) return REC_BUSY;

    bool is_hot = has_hot_prefix(name);
    if (is_hot == hot) {
        strcpy(new_name, name);
        return REC_OK;
    }
    char target[REC_NAME_MAX + 8];
    if (hot) {
        int n = snprintf(target, sizeof target, "%s%s", REC_HOT_PREFIX, name);
        if (n < 0 || (size_t)n > NAME_LIMIT) return REC_IO;
    } else {
        strcpy(target, name + strlen(REC_HOT_PREFIX));
    }
    if (!rec_name_valid(target)) return REC_IO;

    char st_src[REC_NAME_MAX + 16], st_dst[REC_NAME_MAX + 16];
    char th_src[REC_NAME_MAX + 8], th_dst[REC_NAME_MAX + 8];
    char pv_src[REC_NAME_MAX + 12], pv_dst[REC_NAME_MAX + 12];
    if (!thumb_name(name, th_src, sizeof th_src) || !thumb_name(target, th_dst, sizeof th_dst) ||
        !rec_preview_name(name, pv_src, sizeof pv_src) ||
        !rec_preview_name(target, pv_dst, sizeof pv_dst) ||
        !star_name(name, st_src, sizeof st_src) || !star_name(target, st_dst, sizeof st_dst))
        return REC_IO;

    if (path_exists(dir, target) || path_exists(dir, th_dst) ||
        path_exists(dir, pv_dst) || path_exists(dir, st_dst))
        return REC_EXISTS;

    if (!rename_in(dir, name, target)) return REC_IO;
    if (path_exists(dir, th_src) && !rename_in(dir, th_src, th_dst)) return REC_IO;
    if (path_exists(dir, pv_src) && !rename_in(dir, pv_src, pv_dst)) return REC_IO;
    if (path_exists(dir, st_src) && !rename_in(dir, st_src, st_dst)) return REC_IO;
    strcpy(new_name, target);
    return REC_OK;
}

/* ---- open --------------------------------------------------------------- */

static rec_status_t open_regular(const char *dir, const char *name, int *fd, uint64_t *size) {
    char p[PATH_MAX];
    if (!join(p, sizeof p, dir, name)) return REC_NOT_FOUND;
    int f = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (f < 0) return REC_NOT_FOUND;
    struct stat st;
    if (fstat(f, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(f);
        return REC_NOT_FOUND;
    }
    *fd = f;
    *size = (uint64_t)st.st_size;
    return REC_OK;
}

rec_status_t rec_open_video(const char *dir, const char *name, const rec_current_t *cur, int *fd,
                            uint64_t *size) {
    if (!rec_name_valid(name)) return REC_NOT_FOUND;
    int f;
    uint64_t sz;
    rec_status_t r = open_regular(dir, name, &f, &sz);
    if (r != REC_OK) return r;
    if (rec_is_current(cur, name)) {
        close(f);
        return REC_BUSY;
    }
    *fd = f;
    *size = sz;
    return REC_OK;
}

rec_status_t rec_open_thumb(const char *dir, const char *name, int *fd, uint64_t *size) {
    if (!rec_name_valid(name)) return REC_NOT_FOUND;
    char tn[REC_NAME_MAX + 8];
    if (!thumb_name(name, tn, sizeof tn)) return REC_NOT_FOUND;
    if (!is_regular(dir, name, NULL)) return REC_NOT_FOUND;
    return open_regular(dir, tn, fd, size);
}

rec_status_t rec_open_preview(const char *dir, const char *name, const rec_current_t *cur, int *fd,
                              uint64_t *size) {
    if (!rec_name_valid(name)) return REC_NOT_FOUND;
    char pn[REC_NAME_MAX + 12];
    if (!rec_preview_name(name, pn, sizeof pn)) return REC_NOT_FOUND;
    if (!is_regular(dir, name, NULL)) return REC_NOT_FOUND;
    if (rec_is_current(cur, name)) return REC_BUSY;
    return open_regular(dir, pn, fd, size);
}
