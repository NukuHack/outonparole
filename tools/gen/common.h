// shared helpers for the build tool (tools/gen). plain C11 + POSIX;
#ifndef MK_COMMON_H
#define MK_COMMON_H
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__)
#define MK_NORETURN __attribute__((noreturn))
#define MK_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define MK_NORETURN
#define MK_PRINTF(a, b)
#endif

void die(const char *fmt, ...) MK_NORETURN MK_PRINTF(1, 2);
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);

// growable byte string; always NUL-terminated
typedef struct { char *p; size_t len, cap; } Str;
void str_put(Str *s, const void *d, size_t n);
void str_puts(Str *s, const char *z);
void str_printf(Str *s, const char *fmt, ...) MK_PRINTF(2, 3);

// whole-file read; the result has one extra NUL byte. slurp_text also turns CRLF into LF
// 
unsigned char *slurp(const char *path, size_t *n);
char *slurp_text(const char *path, size_t *n);
void spit(const char *path, const void *d, size_t n);
int file_exists(const char *path);
void make_dirs(const char *path);  // mkdir -p


// bytes as a C initializer body: `per` values per line joined by ',', lines joined by ",\n"
void csv_body(Str *s, const unsigned char *d, size_t n, int per);


// whitespace helpers (ASCII)
int is_word(int c);

// raw lzma stream: props byte, then the data. only built with -DHAVE_LZMA (needs liblzma)
size_t lz_pack(const unsigned char *in, size_t n, int lc, unsigned dict, unsigned char **out);
#endif
