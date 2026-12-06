// the asset generators behind nob.c; each takes the arguments after its own name
#ifndef GEN_H
#define GEN_H
int cmd_placeholders(int argc, char **argv);   // build/assets.c: box models
int cmd_import_wasm(int argc, char **argv);    // build/assets.c from the browser build's wasm
int cmd_pack_sfx(int argc, char **argv);       // build/sfx.c: the .ogg clips, embedded
int cmd_icon(int argc, char **argv);           // build/game_icon.c or a Windows .ico from assets/icon.svg
#endif
