// build tool for Out on Parole: the generators the Makefile runs. one binary, one subcommand per job.
//   mk shaders | glfwmap | gladtrim | icon | check-size | pack | pack-sfx | rl | xrun   (see each source file)
#include "mk.h"
#include <stdio.h>
#include <string.h>

static const struct { const char *name; int (*run)(int, char **); } cmds[] = {
    { "shaders", cmd_shaders }, { "glfwmap", cmd_glfwmap }, { "gladtrim", cmd_gladtrim }, { "icon", cmd_icon },
    { "check-size", cmd_check_size }, { "pack", cmd_pack }, { "pack-sfx", cmd_pack_sfx }, { "rl", cmd_rl },
    { "xrun", cmd_xrun },
};

int main(int argc, char **argv)
{
    if (argc >= 2)
        for (size_t i = 0; i < sizeof cmds / sizeof *cmds; i++)
            if (!strcmp(argv[1], cmds[i].name)) return cmds[i].run(argc - 2, argv + 2);
    fprintf(stderr, "usage: mk <command> [args]\ncommands:");
    for (size_t i = 0; i < sizeof cmds / sizeof *cmds; i++) fprintf(stderr, " %s", cmds[i].name);
    fputc('\n', stderr);
    return 2;
}
