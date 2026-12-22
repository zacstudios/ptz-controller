#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../camdb.h"
static unsigned char buf[65536];
int main(int argc, char **argv)
{
    /* t <in> <out> [op args...]: op = none | put id ip port user pass|- | del id */
    struct camdb d; FILE *f = fopen(argv[1], "rb"); int r;
    d.db = buf; d.len = fread(buf, 1, sizeof buf, f); fclose(f);
    r = camdb_load(&d); if (r) { printf("load %d\n", r); return 1; }
    if (argc > 3 && !strcmp(argv[3], "put")) {
        r = camdb_put(&d, atoi(argv[4]), argv[5], atoi(argv[6]), argv[7], strcmp(argv[8], "-") ? argv[8] : NULL);
        printf("put -> %d\n", r); if (r < 0) return 2;
    } else if (argc > 3 && !strcmp(argv[3], "del")) {
        r = camdb_del(&d, atoi(argv[4])); printf("del -> %d\n", r); if (r < 0) return 2;
    }
    r = camdb_store(&d); if (r) { printf("store %d\n", r); return 3; }
    f = fopen(argv[2], "wb"); fwrite(buf, 1, d.len, f); fclose(f);
    for (r = 0; r < d.n; r++) printf("  %u %s %u %s %s %u\n", d.c[r].id, d.c[r].ip, d.c[r].port, d.c[r].user, d.c[r].pass[0] ? "(pw)" : "(none)", d.c[r].type);
    return 0;
}
