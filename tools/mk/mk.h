// subcommands of the build tool; each takes the arguments after its own name
#ifndef MK_H
#define MK_H
int cmd_shaders(int argc, char **argv);
int cmd_glfwmap(int argc, char **argv);
int cmd_gladtrim(int argc, char **argv);
int cmd_icon(int argc, char **argv);
int cmd_check_size(int argc, char **argv);
int cmd_pack(int argc, char **argv);
int cmd_pack_sfx(int argc, char **argv);
int cmd_rl(int argc, char **argv);
int cmd_xrun(int argc, char **argv);
#endif
