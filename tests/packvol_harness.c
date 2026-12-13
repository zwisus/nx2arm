// PC harness: reads an NX2C file made by porter/packfile.py and checks a few
// lookups/stat/reads/listings. Built with the machine's own cc, no Android.
//   cc -I nxnative/dm/host tests/packvol_harness.c nxnative/dm/host/packvol.c -o /tmp/pvtest
//   /tmp/pvtest <file.nx2c> <rel path> <expected size>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "packvol.h"

int main(int argc, char **argv) {
    if (argc != 4) { fprintf(stderr, "usage: %s <container> <rel> <size>\n", argv[0]); return 2; }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { perror("open"); return 1; }
    pv_vol *v = pv_open(fd);
    if (!v) { fprintf(stderr, "pv_open failed\n"); return 1; }
    printf("entries=%u\n", pv_count(v));
    struct stat st;
    if (pv_stat(v, argv[2], &st)) { fprintf(stderr, "pv_stat(%s) failed\n", argv[2]); return 1; }
    printf("stat size=%lld mode=%o\n", (long long)st.st_size, st.st_mode & 07777);
    if (st.st_size != atoll(argv[3])) { fprintf(stderr, "size mismatch\n"); return 1; }
    if (S_ISREG(st.st_mode)) {
        uint64_t want = (uint64_t)st.st_size;
        void *buf = malloc(want ? want : 1);
        uint32_t idx; if (!pv_find(v, argv[2], &idx)) return 1;
        ssize_t got = pv_pread(v, idx, buf, want, 0);
        printf("read=%zd of %llu\n", got, (unsigned long long)want);
        if ((uint64_t)got != want) return 1;
        free(buf);
    }
    pv_child kids[64]; int need = 0;
    int n = pv_children(v, "RomFS", kids, 64, &need);
    printf("RomFS children=%d (need=%d):", n, need);
    for (int i = 0; i < n; i++) printf(" %.*s%c", (int)kids[i].len, kids[i].name, kids[i].type ? 'f' : 'd');
    printf("\n");
    pv_close(v); close(fd);
    return 0;
}
