#ifndef NX2A_PACKFS_H
#define NX2A_PACKFS_H
// Optional single-file data pack, wired into hle_fs.c. See porter/packfile.py.
// A mount whose directory is "@nx2c@<prefix>" is a packed mount: its files are
// container entries under <prefix>/. Everything else stays an ordinary path.
// No DM_PACKVOL -> none of these helpers do anything, so a directory port is
// byte-for-byte the same as before.
#include <stdint.h>
#include <sys/stat.h>

#define PF_FD_BIT 0x40000000u          // virtual file handles for container files
#define PF_ISFD(h) (((uint32_t)(h) & PF_FD_BIT) != 0)

void pf_init(void);                    // open DM_PACKVOL once, at host start
int  pf_active(void);

// File/stat/path helpers. Each returns 0 = "not mine, use the real syscall",
// 1 = handled (*err holds errno on failure).
int  pf_open(const char *hp, int readonly, uint32_t *out_fd, int *err);
int  pf_pread(uint32_t fd, void *buf, uint64_t off, size_t n, ssize_t *got, int *err);
int  pf_fstat(uint32_t fd, struct stat *st, int *err);
void pf_close(uint32_t fd);
int  pf_stat(const char *hp, struct stat *st, int *err);
int  pf_isfile(const char *hp);        // 1 = a container file, 0 = let open(2) decide

// Directory helpers, used only after pf_isdir() says a path is a packed dir.
int  pf_dir(const char *hp, uint32_t *out_idx, int *err);
int  pf_children(uint32_t dir_idx, void *buf, size_t cap);   // DirectoryEntry[]; count
int  pf_isdir(const char *hp);
// Fill a caller's DirectoryEntry snapshot from a packed dir. out is
// {char name[0x301]; pad[3]; s8 type; pad[3]; s64 size}[] (0x310 each).
// Returns the number filled, or -1 on error; cap is the array length.
int  pf_snapshot(const char *hp, void *out, int cap);

#endif
