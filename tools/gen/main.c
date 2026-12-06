// asset generators for Out on Parole. nob.c builds this and runs it from the repository root:
//   gen placeholders [--lzma] | gen import-wasm FILE | gen pack-sfx [--ffmpeg] | gen icon <icon.svg> <out.ico|out.c>
#include "gen.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc >= 2) {
        if (!strcmp(argv[1], "placeholders")) return cmd_placeholders(argc - 2, argv + 2);
        if (!strcmp(argv[1], "import-wasm")) return cmd_import_wasm(argc - 2, argv + 2);
        if (!strcmp(argv[1], "pack-sfx")) return cmd_pack_sfx(argc - 2, argv + 2);
        if (!strcmp(argv[1], "icon")) return cmd_icon(argc - 2, argv + 2);
    }
    fprintf(stderr, "usage: gen placeholders [--lzma] | import-wasm FILE | pack-sfx [--ffmpeg] | icon <icon.svg> <out>\n");
    return 2;
}
