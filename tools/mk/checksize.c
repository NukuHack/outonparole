// measures a release executable and its accompanying distribution files.
// usage: mk check-size [--limit BYTES] EXE [FILE...]
#include "common.h"
#include "mk.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void usage_error(const char *msg)
{
    fprintf(stderr, "usage: mk check-size [--limit LIMIT] executable [required_files ...]\nmk check-size: error: %s\n", msg);
    exit(2);
}

int cmd_check_size(int argc, char **argv)
{
    long long limit = 1500000;
    const char *paths[256];
    int np = 0;
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i], *val = NULL;
        if (!strcmp(a, "--limit")) {
            if (i + 1 >= argc) usage_error("argument --limit: expected one argument");
            val = argv[++i];
        } else if (!strncmp(a, "--limit=", 8)) {
            val = a + 8;
        }
        if (val) {
            char *end;
            errno = 0;
            limit = strtoll(val, &end, 10);
            if (!*val || *end || errno) {
                char m[256];
                snprintf(m, sizeof m, "argument --limit: invalid int value: '%s'", val);
                usage_error(m);
            }
        } else if (np < 256) {
            paths[np++] = a;
        }
    }
    if (np < 1) usage_error("the following arguments are required: executable");
    if (limit <= 0) usage_error("--limit must be positive");

    long long sizes[256], total = 0;
    int ns = 0;
    for (int i = 0; i < np; i++) {
        int dup = 0;
        for (int j = 0; j < i; j++) {  // each file counts once, however it was spelled
            char *a = full_path(paths[i]), *b = full_path(paths[j]);
            dup |= !strcmp(a, b);
            free(a);
            free(b);
        }
        if (dup) continue;
        struct stat st;
        if (stat(paths[i], &st) || !S_ISREG(st.st_mode)) {
            char m[4352];
            char *rp = full_path(paths[i]);
            snprintf(m, sizeof m, "missing distribution file: %s", rp);
            free(rp);
            usage_error(m);
        }
        sizes[ns++] = (long long)st.st_size;
        total += (long long)st.st_size;
    }
    printf("%s: %lld bytes executable, %lld bytes distribution\n", paths[0], sizes[0], total);
    if (total >= limit) {
        fprintf(stderr, "Distribution must be smaller than %lld bytes.\n", limit);
        return 1;
    }
    if (total > 1000000) printf("Distribution exceeds the preferred 1,000,000-byte size.\n");
    return 0;
}
