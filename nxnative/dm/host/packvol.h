#ifndef NX2A_PACKVOL_H
#define NX2A_PACKVOL_H
// Read-only NX2C container volume (see porter/packfile.py). The file is kept
// as a borrowed descriptor; pv_open does not own or close it.
#include <stdint.h>
#include <sys/stat.h>

#define PV_FILE 1
#define PV_DIR  0

typedef struct { const char *name; size_t len; uint8_t type; } pv_child;
typedef struct {
    char *name; size_t name_len;   // borrowed: points into the volume's name buffer
    uint8_t type, flags;
    uint64_t off, size, raw_size;
} pv_ent;

typedef struct pv_vol pv_vol;

pv_vol *pv_open(int fd);                 // NULL + errno on a bad container
void pv_close(pv_vol *);
uint32_t pv_count(const pv_vol *);
const pv_ent *pv_at(const pv_vol *, uint32_t);
int pv_find(const pv_vol *, const char *path, uint32_t *out);   // exact; out = insertion point
const pv_ent *pv_lookup(const pv_vol *, const char *path);
int pv_stat(const pv_vol *, const char *path, struct stat *);
ssize_t pv_pread(const pv_vol *, uint32_t idx, void *buf, size_t n, off_t off);
int pv_children(const pv_vol *, const char *dir, pv_child *out, int cap, int *need);

#endif
