// Single-file data pack overlay for hle_fs.c. See packfs.h.
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <stdio.h>
#include "packfs.h"
#include "packvol.h"

// The host's LOG macro lives in dm.h (which pulls in generated headers); here
// the same lines go straight to stderr, where the host's log is captured.
#define LOG(...) fprintf(stderr, __VA_ARGS__), fputc('\n', stderr)

#define PF_TOKEN "@nx2c@"           // prefix of a packed mount's directory

static pv_vol *g_vol;
static int g_fd = -1;

void pf_init(void) {
    const char *path = getenv("DM_PACKVOL");
    if (!path || !*path) return;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { LOG("[RED] [pack] cannot open %s: %s", path, strerror(errno)); return; }
    pv_vol *v = pv_open(fd);
    if (!v) { LOG("[RED] [pack] %s is not a valid NX2C container: %s", path, strerror(errno)); close(fd); return; }
    g_fd = fd; g_vol = v;
    LOG("[pack] %s: %u entries (single-file data pack)", path, pv_count(v));
}

int pf_active(void) { return g_vol != NULL; }

// "@nx2c@RomFS/x" -> "RomFS/x"; 0 when hp is not a packed path, -1 too long.
static int hp_to_container(const char *hp, char *out, size_t n) {
    size_t ntok = sizeof(PF_TOKEN) - 1;
    if (!hp || strncmp(hp, PF_TOKEN, ntok)) return 0;
    const char *p = hp + ntok;
    while (*p == '/') p++;
    size_t len = strlen(p);
    while (len && p[len - 1] == '/') len--;   // the index stores "RomFS", not "RomFS/" -- opendir passes a trailing slash
    if (len >= n) return -1;
    memcpy(out, p, len); out[len] = 0;
    return 1;
}

// pv_children() only stores at most cap entries but reports the full count in
// *need. Callers must allocate for the full count; a fixed 2048-element stack
// array overflows on RomFS folders with tens of thousands of loose files.
static pv_child *all_children(const char *dir, int *need) {
    if (pv_children(g_vol, dir, NULL, 0, need) < 0) return NULL;
    if (*need <= 0) return NULL;
    pv_child *kids = calloc((size_t)*need, sizeof *kids);
    if (!kids) return NULL;
    if (pv_children(g_vol, dir, kids, *need, need) < 0) { free(kids); return NULL; }
    return kids;
}

int pf_stat(const char *hp, struct stat *st, int *err) {
    char rel[1024]; int k = hp_to_container(hp, rel, sizeof rel);
    if (k <= 0) return 0;
    if (pv_stat(g_vol, rel, st)) { *err = errno ? errno : ENOENT; return 1; }
    return 1;
}

int pf_open(const char *hp, int readonly, uint32_t *out_fd, int *err) {
    char rel[1024]; int k = hp_to_container(hp, rel, sizeof rel);
    if (k <= 0) return 0;                       // not packed: caller uses open()
    if (!readonly) { *err = EROFS; return 1; }
    uint32_t idx;
    if (!pv_find(g_vol, rel, &idx)) { *err = ENOENT; return 1; }
    const pv_ent *e = pv_at(g_vol, idx);
    if (!e || e->type != PV_FILE) { *err = EISDIR; return 1; }
    *out_fd = PF_FD_BIT | idx; return 1;
}

int pf_pread(uint32_t fd, void *buf, size_t n, uint64_t off, ssize_t *got, int *err) {
    if (!PF_ISFD(fd)) return 0;
    ssize_t r = pv_pread(g_vol, fd & ~PF_FD_BIT, buf, n, (off_t)off);
    if (r < 0) *err = errno;
    *got = r; return 1;
}

int pf_fstat(uint32_t fd, struct stat *st, int *err) {
    if (!PF_ISFD(fd)) return 0;
    const pv_ent *e = pv_at(g_vol, fd & ~PF_FD_BIT);
    if (!e) { *err = EBADF; return 1; }
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFREG | 0444;
    st->st_size = (off_t)(e->flags & 1 ? e->raw_size : e->size);
    st->st_nlink = 1; return 1;
}

void pf_close(uint32_t fd) { (void)fd; }        // virtual fds own no descriptor

int pf_isfile(const char *hp) {
    char rel[1024]; int k = hp_to_container(hp, rel, sizeof rel);
    if (k <= 0) return 0;
    struct stat st; return !pv_stat(g_vol, rel, &st) && S_ISREG(st.st_mode);
}

int pf_isdir(const char *hp) {
    char rel[1024]; int k = hp_to_container(hp, rel, sizeof rel);
    if (k <= 0) return 0;
    struct stat st; return !pv_stat(g_vol, rel, &st) && S_ISDIR(st.st_mode);
}

int pf_dir(const char *hp, uint32_t *out_idx, int *err) {
    char rel[1024]; int k = hp_to_container(hp, rel, sizeof rel);
    if (k <= 0) return 0;
    if (!pv_find(g_vol, rel, out_idx)) { *err = ENOENT; return 1; }
    return 1;
}

// Fill a DirectoryEntry snapshot (see hle_fs.c) from a packed directory.
int pf_snapshot(const char *hp, void *out, int cap) {
    char rel[1024]; int k = hp_to_container(hp, rel, sizeof rel);
    if (k <= 0) return -1;
    uint32_t idx;
    if (!pv_find(g_vol, rel, &idx)) return -1;
    const pv_ent *e = pv_at(g_vol, idx);
    if (!e) return -1;
    char dir[1024];
    if (e->name_len + 1 > sizeof dir) return -1;
    memcpy(dir, e->name, e->name_len); dir[e->name_len] = 0;
    int need = 0;
    pv_child *kids = all_children(dir, &need);
    if (!kids && need > 0) return -1;
    const size_t per = 0x310; int n = 0;
    for (int i = 0; i < need && n < cap; i++) {
        uint8_t *o = (uint8_t *)out + (size_t)n * per;
        memset(o, 0, per);
        size_t cl = kids[i].len < 0x300 ? kids[i].len : 0x300;
        memcpy(o, kids[i].name, cl);
        o[0x304] = kids[i].type ? 1 : 0;        // type: ENT_FILE=1 / ENT_DIR=0
        int64_t sz = 0;
        if (kids[i].type) {                     // a file: look up its size by full path
            char full[2048]; int q = snprintf(full, sizeof full, "%s/%.*s", dir, (int)kids[i].len, kids[i].name);
            if (q > 0 && q < (int)sizeof full) { const pv_ent *f = pv_lookup(g_vol, full); if (f) sz = (int64_t)(f->flags & 1 ? f->raw_size : f->size); }
        }
        memcpy(o + 0x308, &sz, 8);              // size at offset 0x308
        n++;
    }
    free(kids);
    return n;
}

int pf_children(uint32_t dir_idx, void *buf, size_t cap) {
    const pv_ent *e = pv_at(g_vol, dir_idx);
    if (!e) return -1;
    char rel[1024];
    if (e->name_len + 1 > sizeof rel) return -1;
    memcpy(rel, e->name, e->name_len); rel[e->name_len] = 0;
    int need = 0;
    pv_child *kids = all_children(rel, &need);
    if (!kids && need > 0) return -1;
    const size_t per = 0x310, max = cap / per; size_t n = 0;
    for (int i = 0; i < need && n < max; i++) {
        uint8_t *o = (uint8_t *)buf + n * per;
        memset(o, 0, per);
        size_t cl = kids[i].len < 0x300 ? kids[i].len : 0x300;
        memcpy(o, kids[i].name, cl);
        o[0x304] = kids[i].type ? 1 : 0;        // DirectoryEntry.type offset
        n++;
    }
    free(kids);
    return (int)n;
}
