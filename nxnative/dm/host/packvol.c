// NX2C container reader (porter/packfile.py writes the file). A read-only
// volume over one file, so the host can read a port's bulk data (RomFS, mods,
// aoc, sysdata) without extracting 200,000 small files onto the device.
//
// Deliberately self-contained: it uses only pread(2) on a descriptor the
// front end opens, so it works inside libdmhost.so and in a PC test harness.
// Paths are relative POSIX paths from the container root ("RomFS/x", "mods/y");
// the caller (hle_fs.c) translates a mount's guest path to that form.
//
// Layout: see porter/packfile.py. All integers little-endian, host is arm64
// (little-endian); the byte reads below do not depend on struct packing.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "packvol.h"

#define PV_MAGIC "NX2CONT1"
#define PV_HDR 64
#define PV_ENT 40
#define PV_ALIGN 16

// Little-endian readers (arm64 is LE, but keep this explicit for a PC harness
// built on a big-endian host and for clarity).
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32; }

struct pv_vol {
    int fd;                 // borrowed: the caller owns and closes it
    uint64_t index_off, index_len, data_off, total;
    uint32_t count;
    uint8_t *names; size_t names_len;
    pv_ent *ents;           // count entries, name as offset/len into names
};

static int rd_exact(int fd, void *buf, size_t n, off_t off) {
    uint8_t *b = buf; size_t got = 0;
    while (got < n) {
        ssize_t r = pread(fd, b + got, n - got, off + (off_t)got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

pv_vol *pv_open(int fd) {
    uint8_t h[PV_HDR];
    if (rd_exact(fd, h, sizeof h, 0)) return NULL;
    if (memcmp(h, PV_MAGIC, 8) || le32(h + 8) != 1) { errno = EINVAL; return NULL; }
    uint64_t io = le64(h + 16), il = le64(h + 24), doff = le64(h + 32), total = le64(h + 40);
    uint64_t count = le64(h + 48);
    if (count > (1u << 24) || il != count * PV_ENT || io < PV_HDR || io + il > total || doff != io + il || il > (1u << 30)) {
        errno = EINVAL; return NULL;
    }
    pv_vol *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->fd = fd; v->index_off = io; v->index_len = il; v->data_off = doff; v->total = total; v->count = (uint32_t)count;
    v->names_len = (size_t)(io - PV_HDR);
    v->names = malloc(v->names_len ? v->names_len : 1);
    v->ents = calloc(count ? (size_t)count : 1, sizeof *v->ents);
    if (!v->names || !v->ents || rd_exact(fd, v->names, v->names_len, PV_HDR)) { pv_close(v); errno = ENOMEM; return NULL; }
    uint8_t *raw = malloc((size_t)il);
    if (!raw || rd_exact(fd, raw, (size_t)il, (off_t)io)) { free(raw); pv_close(v); errno = ENOMEM; return NULL; }
    for (uint32_t i = 0; i < v->count; i++) {
        const uint8_t *e = raw + (size_t)i * PV_ENT;
        uint64_t no = le64(e), nl = le32(e + 8);
        if (no + nl > v->names_len) { free(raw); pv_close(v); errno = EINVAL; return NULL; }
        v->ents[i].name = (char *)v->names + (size_t)no;
        v->ents[i].name_len = (size_t)nl;
        v->ents[i].type = e[12];
        v->ents[i].flags = e[13];
        v->ents[i].off = le64(e + 16);
        v->ents[i].size = le64(e + 24);
        v->ents[i].raw_size = le64(e + 32);
    }
    free(raw);
    // The writer sorts paths; a linear scan is fine for listing, and lookups
    // use binary search over name/name_len.
    return v;
}

void pv_close(pv_vol *v) {
    if (!v) return;
    free(v->names); free(v->ents); free(v);
}

uint32_t pv_count(const pv_vol *v) { return v ? v->count : 0; }

const pv_ent *pv_at(const pv_vol *v, uint32_t i) { return v && i < v->count ? &v->ents[i] : NULL; }

int pv_cmp(const pv_ent *e, const char *path, size_t len) {
    size_t n = e->name_len < len ? e->name_len : len;
    int c = memcmp(e->name, path, n);
    return c ? c : (e->name_len < len ? -1 : e->name_len > len ? 1 : 0);
}

int pv_find(const pv_vol *v, const char *path, uint32_t *out) {
    size_t len = strlen(path);
    uint32_t lo = 0, hi = v->count;
    while (lo < hi) {
        uint32_t m = lo + (hi - lo) / 2;
        if (pv_cmp(&v->ents[m], path, len) < 0) lo = m + 1; else hi = m;
    }
    if (out) *out = lo;
    if (lo < v->count && pv_cmp(&v->ents[lo], path, len) == 0) return 1;
    return 0;
}

const pv_ent *pv_lookup(const pv_vol *v, const char *path) {
    uint32_t i;
    return pv_find(v, path, &i) ? &v->ents[i] : NULL;
}

int pv_stat(const pv_vol *v, const char *path, struct stat *st) {
    const pv_ent *e = pv_lookup(v, path);
    if (!e) { errno = ENOENT; return -1; }
    memset(st, 0, sizeof *st);
    st->st_mode = (e->type == PV_DIR ? S_IFDIR : S_IFREG) | (e->type == PV_DIR ? 0755 : 0444);
    st->st_size = (off_t)(e->type == PV_DIR ? 0 : (e->flags & 1 ? e->raw_size : e->size));
    st->st_nlink = 1;
    return 0;
}

ssize_t pv_pread(const pv_vol *v, uint32_t idx, void *buf, size_t n, off_t off) {
    const pv_ent *e = pv_at(v, idx);
    if (!e || e->type != PV_FILE || (e->flags & 1)) { errno = EINVAL; return -1; }
    if (off < 0 || (uint64_t)off >= e->size) return 0;
    uint64_t avail = e->size - (uint64_t)off;
    if (n > avail) n = (size_t)avail;
    uint8_t *b = buf; size_t got = 0;
    while (got < n) {
        ssize_t r = pread(v->fd, b + got, n - got, (off_t)(e->off + (uint64_t)off + got));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    return (ssize_t)got;
}

// List the direct children of dir ("": the root). Writes at most cap entries
// and returns how many were written; sets *need to the total available so the
// caller can tell that it was truncated. Names are borrowed pointers into the
// volume's name buffer (valid while v lives), pointing at the child component.
int pv_children(const pv_vol *v, const char *dir, pv_child *out, int cap, int *need) {
    char pref[1024]; size_t pl = 0;
    if (dir && *dir && strcmp(dir, ".")) {
        pl = strlen(dir);
        if (pl + 2 > sizeof pref) { errno = ENAMETOOLONG; return -1; }
        memcpy(pref, dir, pl); pref[pl++] = '/';
    }
    int n = 0;
    for (uint32_t i = 0; i < v->count; i++) {
        const pv_ent *e = &v->ents[i];
        if (pl && (e->name_len <= pl || memcmp(e->name, pref, pl))) continue;
        const char *rest = e->name + pl; size_t rl = e->name_len - pl;
        const char *slash = memchr(rest, '/', rl);
        size_t cl = slash ? (size_t)(slash - rest) : rl;
        if (!cl) continue;
        int type = (e->type == PV_DIR && e->name_len == pl + cl) ? PV_DIR :
                   (slash ? PV_DIR : PV_FILE);
        // de-duplicate: a stored dir entry and its first file share a prefix.
        // With out == NULL this call is only counting entries (cap == 0), so
        // there is no array to inspect for duplicates.
        if (n && out) {
            int dup = 0;
            for (int j = 0; j < n; j++)
                if (out[j].len == cl && !memcmp(out[j].name, rest, cl)) { dup = 1; break; }
            if (dup) continue;
        }
        if (n < cap && out) { out[n].name = rest; out[n].len = cl; out[n].type = type; }
        n++;
    }
    if (need) *need = n;
    return n > cap ? cap : n;
}
