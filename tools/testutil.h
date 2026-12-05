// small helpers shared by the network test programs (POSIX: Linux and macOS).
// processes with piped output and timeouts, loopback UDP sockets, and a CHECK macro.
#ifndef TESTUTIL_H
#define TESTUTIL_H
#define _XOPEN_SOURCE 700
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define ADDRESS "127.0.0.1"

static void fail(const char *file, int line, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "FAILED %s:%d: ", file, line);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}
#define CHECK(cond, ...) do { if (!(cond)) fail(__FILE__, __LINE__, "" __VA_ARGS__); } while (0)

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void sleep_s(double s)
{
    struct timespec t = { (time_t)s, (long)((s - (double)(time_t)s) * 1e9) };
    while (nanosleep(&t, &t) && errno == EINTR) {}
}

// ---- growable text
typedef struct { char *p; size_t n; } Text;
static void text_add(Text *t, const char *d, size_t n)
{
    t->p = realloc(t->p, t->n + n + 1);
    memcpy(t->p + t->n, d, n);
    t->n += n;
    t->p[t->n] = 0;
}
static const char *text_str(const Text *t) { return t->p ? t->p : ""; }
static int contains(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }
static char *first_line(const char *s)   // malloc'd copy of the first line
{
    const char *e = strchr(s, '\n');
    size_t n = e ? (size_t)(e - s) : strlen(s);
    char *r = malloc(n + 1);
    memcpy(r, s, n);
    r[n] = 0;
    return r;
}

// ---- processes
typedef struct { pid_t pid; int out, err; int done, status; } Proc;
enum { P_OUT = 1, P_ERR = 2 };   // pipe stdout / stderr; otherwise the child inherits stderr and stdout

// pipes: P_OUT | P_ERR; err_file: send stderr to this file instead; quiet_out: stdout to /dev/null; env: "K=V" or NULL
static Proc spawn(char *const argv[], int pipes, const char *err_file, int quiet_out, const char *cwd, const char *env)
{
    int po[2] = { -1, -1 }, pe[2] = { -1, -1 };
    if (pipes & P_OUT) CHECK(!pipe(po), "pipe");
    if (pipes & P_ERR) CHECK(!pipe(pe), "pipe");
    fflush(NULL);
    pid_t pid = fork();
    CHECK(pid >= 0, "fork");
    if (!pid) {
        if (pipes & P_OUT) { dup2(po[1], 1); close(po[0]); close(po[1]); }
        if (pipes & P_ERR) { dup2(pe[1], 2); close(pe[0]); close(pe[1]); }
        if (quiet_out) { int n = open("/dev/null", O_WRONLY); dup2(n, 1); close(n); }
        if (err_file) { int f = open(err_file, O_WRONLY | O_CREAT | O_TRUNC, 0644); dup2(f, 2); close(f); }
        if (cwd && chdir(cwd)) _exit(126);
        if (env) putenv((char *)env);
        execv(argv[0], argv);
        perror(argv[0]);
        _exit(127);
    }
    if (pipes & P_OUT) close(po[1]);
    if (pipes & P_ERR) close(pe[1]);
    Proc p = { pid, po[0], pe[0], 0, 0 };
    return p;
}

static int exit_code(int st) { return WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st); }

// still running? (reaps it if it has finished)
static int running(Proc *p)
{
    if (p->done) return 0;
    int st;
    pid_t r = waitpid(p->pid, &st, WNOHANG);
    if (r == p->pid) { p->done = 1; p->status = exit_code(st); return 0; }
    return 1;
}

// exit code, or INT32_MIN if it did not finish in time
static int wait_for(Proc *p, double timeout)
{
    double end = now_s() + timeout;
    while (running(p)) {
        if (now_s() > end) return INT32_MIN;
        sleep_s(0.01);
    }
    return p->status;
}

static void terminate(Proc *p)
{
    if (!running(p)) return;
    kill(p->pid, SIGTERM);
    if (wait_for(p, 8) == INT32_MIN) { kill(p->pid, SIGKILL); wait_for(p, 2); }
}

// read the piped output until it closes (or `timeout`), then wait for the exit. -1 = timed out
static int communicate(Proc *p, double timeout, Text *out, Text *err)
{
    double end = now_s() + timeout;
    while (p->out >= 0 || p->err >= 0) {
        struct pollfd f[2] = { { p->out, POLLIN, 0 }, { p->err, POLLIN, 0 } };
        double left = end - now_s();
        if (left <= 0) return -1;
        if (poll(f, 2, (int)(left * 1000) + 1) <= 0) continue;
        for (int i = 0; i < 2; i++) {
            int *fd = i ? &p->err : &p->out;
            if (*fd < 0 || !(f[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            char buf[4096];
            ssize_t n = read(*fd, buf, sizeof buf);
            if (n > 0) text_add(i ? err : out, buf, (size_t)n);
            else { close(*fd); *fd = -1; }
        }
    }
    double left = end - now_s();
    return wait_for(p, left > 0 ? left : 0) == INT32_MIN ? -1 : 0;
}

// subprocess.run(capture_output=True, timeout=...): the test fails if it does not finish in time
static int run_capture(char *const argv[], double timeout, Text *out, Text *err)
{
    Proc p = spawn(argv, P_OUT | P_ERR, NULL, 0, NULL, NULL);
    if (communicate(&p, timeout, out, err) < 0) { terminate(&p); fail(__FILE__, __LINE__, "%s did not finish in %.0f s", argv[1] ? argv[1] : argv[0], timeout); }
    return p.status;
}

// one line (up to \n) from a piped stdout, waiting up to `timeout`; malloc'd without the newline
static char *read_line(Proc *p, double timeout)
{
    Text t = { 0 };
    double end = now_s() + timeout;
    for (;;) {
        if (t.p && memchr(t.p, '\n', t.n)) break;
        double left = end - now_s();
        CHECK(left > 0, "timed out waiting for a line of output");
        struct pollfd f = { p->out, POLLIN, 0 };
        if (poll(&f, 1, (int)(left * 1000) + 1) <= 0) continue;
        char c;
        ssize_t n = read(p->out, &c, 1);   // a byte at a time: nothing past the newline is consumed
        if (n <= 0) break;
        text_add(&t, &c, 1);
    }
    return first_line(text_str(&t));
}

// ---- loopback UDP
static struct sockaddr_in addr_of(int port)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    inet_pton(AF_INET, ADDRESS, &a.sin_addr);
    return a;
}

static int udp_socket(int bind_loopback)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(s >= 0, "socket");
    if (bind_loopback) {
        struct sockaddr_in a = addr_of(0);
        CHECK(!bind(s, (struct sockaddr *)&a, sizeof a), "bind");
    }
    return s;
}

static int bound_port(int s)
{
    struct sockaddr_in a;
    socklen_t l = sizeof a;
    CHECK(!getsockname(s, (struct sockaddr *)&a, &l), "getsockname");
    return ntohs(a.sin_port);
}

static int free_port(void)
{
    int s = udp_socket(1), p = bound_port(s);
    close(s);
    return p;
}

static void send_to(int s, const void *d, size_t n, int port)
{
    struct sockaddr_in a = addr_of(port);
    sendto(s, d, n, 0, (struct sockaddr *)&a, sizeof a);
}

// recv with a timeout; returns the length, or -1 on timeout (and on a refused/reset error, like Python's
// TimeoutError / ConnectionResetError pair that the tests treat the same way)
static ssize_t recv_for(int s, void *buf, size_t cap, double timeout)
{
    struct pollfd f = { s, POLLIN, 0 };
    int ms = (int)(timeout * 1000 + 0.5);
    if (poll(&f, 1, ms) <= 0) return -1;
    ssize_t n = recv(s, buf, cap, 0);
    return n < 0 ? -1 : n;
}

static int rm_cb(const char *path, const struct stat *st, int flag, struct FTW *w)
{
    (void)st; (void)flag; (void)w;
    return remove(path);
}
static void remove_tree(const char *path) { nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS); }

// ---- 20-byte "OOPN" datagram header: magic, version, kind, pad, session, player, value (network order)
static void put32(unsigned char *b, uint32_t v) { b[0] = (unsigned char)(v >> 24); b[1] = (unsigned char)(v >> 16); b[2] = (unsigned char)(v >> 8); b[3] = (unsigned char)v; }
static uint32_t get32(const unsigned char *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
#endif
