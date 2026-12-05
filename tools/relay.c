// Bounded, single-room UDP relay for a private Out on Parole group.
//   cc -O2 -o relay tools/relay.c        (add -lws2_32 -lbcrypt on Windows)
//   ./relay --advertise YOUR_RELAY_IPV4 [--listen 0.0.0.0] [--port 39721]
// prints "Invite IP/KEY" once listening; OOP_RELAY_KEY (32 hex digits) fixes the key instead of a random one.
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
typedef int socklen_t;
#define CLOSESOCK closesocket
static double now_s(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
static int transient(void) { int e = WSAGetLastError(); return e == WSAECONNRESET || e == WSAEMSGSIZE || e == WSAEINTR; }
static void random_bytes(unsigned char *b, size_t n)
{
    if (BCryptGenRandom(NULL, b, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) { fputs("relay: no random source\n", stderr); exit(1); }
}
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#define CLOSESOCK close
static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}
static int transient(void) { return errno == ECONNRESET || errno == ECONNREFUSED || errno == EINTR; }
static void random_bytes(unsigned char *b, size_t n)
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(b, 1, n, f) != n) { fputs("relay: no random source\n", stderr); exit(1); }
    fclose(f);
}
#endif

enum { HEADER = 24, PEERS = 8, GAME_MIN = 20, GAME_MAX = 1044 };
enum { REGISTER = 1, ACK, DATA, HOST_DATA, BYE };
#define TIMEOUT 12.0   // seconds of silence before the host or a guest is dropped

typedef struct sockaddr_in Ep;
typedef struct { int used; Ep addr; double heard; } Client;                 // guest slots 1..PEERS
typedef struct { int used; Ep addr; double balance, last; } Budget;
enum { NBUDGET = 64 };

static int sock = -1;
static unsigned char key[16];
static int have_host;
static Ep host;
static double host_seen;
static Client clients[PEERS + 1];
static Budget budgets[NBUDGET];

static int same(const Ep *a, const Ep *b) { return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port; }

static void send_to(const Ep *to, int kind, int channel, const unsigned char *payload, size_t n)
{
    unsigned char out[HEADER + 1100];
    memcpy(out, "OOPR", 4);
    out[4] = (unsigned char)kind;
    out[5] = (unsigned char)channel;
    out[6] = out[7] = 0;
    memcpy(out + 8, key, 16);
    if (n) memcpy(out + HEADER, payload, n);
    sendto(sock, (const char *)out, (int)(HEADER + n), 0, (const struct sockaddr *)to, sizeof *to);
}

static void budget_drop(const Ep *e)
{
    for (int i = 0; i < NBUDGET; i++) if (budgets[i].used && same(&budgets[i].addr, e)) budgets[i].used = 0;
}

// a token bucket per endpoint: `limit` packets a second
static int permitted(const Ep *e, double now, double limit)
{
    Budget *b = NULL, *oldest = &budgets[0];
    for (int i = 0; i < NBUDGET; i++) {
        if (budgets[i].used && same(&budgets[i].addr, e)) { b = &budgets[i]; break; }
        if (!budgets[i].used) { if (!b) b = &budgets[i]; }
        else if (oldest->used && budgets[i].last < oldest->last) oldest = &budgets[i];
    }
    double balance = limit;
    if (b && b->used && same(&b->addr, e)) {
        balance = b->balance + (now - b->last) * limit;
    } else {
        if (!b) b = oldest;      // table full: forget the quietest endpoint
        b->used = 1;
        b->addr = *e;
    }
    if (balance > limit) balance = limit;
    b->balance = balance - 1 > 0 ? balance - 1 : 0;
    b->last = now;
    return balance >= 1;
}

static void forget_all(void)
{
    have_host = 0;
    memset(clients, 0, sizeof clients);
    memset(budgets, 0, sizeof budgets);
}

static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static void usage_error(const char *msg)
{
    fprintf(stderr, "usage: relay --advertise IPV4 [--listen IPV4] [--port PORT]\nrelay: error: %s\n", msg);
    exit(2);
}

static struct in_addr ipv4(const char *opt, const char *s)
{
    struct in_addr a;
    if (inet_pton(AF_INET, s, &a) != 1) {
        char m[256];
        snprintf(m, sizeof m, "argument %s: invalid IPv4Address value: '%s'", opt, s);
        usage_error(m);
    }
    return a;
}

int main(int argc, char **argv)
{
    const char *listen_s = "0.0.0.0", *adv_s = NULL;
    long port = 39721;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = NULL;
        const char *opts[3] = { "--listen", "--advertise", "--port" };
        int which = -1;
        for (int k = 0; k < 3; k++) {
            size_t l = strlen(opts[k]);
            if (!strcmp(a, opts[k])) {
                if (i + 1 >= argc) { char m[128]; snprintf(m, sizeof m, "argument %s: expected one argument", a); usage_error(m); }
                v = argv[++i]; which = k;
            } else if (!strncmp(a, opts[k], l) && a[l] == '=') { v = a + l + 1; which = k; }
        }
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            puts("usage: relay --advertise IPV4 [--listen IPV4] [--port PORT]\n\nBounded, single-room UDP relay for a private Out on Parole group.");
            return 0;
        }
        if (which < 0) { char m[256]; snprintf(m, sizeof m, "unrecognized arguments: %s", a); usage_error(m); }
        if (which == 0) listen_s = v;
        else if (which == 1) adv_s = v;
        else {
            char *end;
            port = strtol(v, &end, 10);
            if (!*v || *end) { char m[256]; snprintf(m, sizeof m, "argument --port: invalid int value: '%s'", v); usage_error(m); }
        }
    }
    if (!adv_s) usage_error("the following arguments are required: --advertise");
    struct in_addr listen_a = ipv4("--listen", listen_s), adv_a = ipv4("--advertise", adv_s);
    if (port < 0 || port > 65535) { fprintf(stderr, "relay: port out of range\n"); return 1; }

    const char *env = getenv("OOP_RELAY_KEY");
    if (env && *env) {
        size_t l = strlen(env);
        if (l != 32) usage_error("OOP_RELAY_KEY must contain 32 hexadecimal digits");
        for (int i = 0; i < 16; i++) {
            int hi = hexval(env[2 * i]), lo = hexval(env[2 * i + 1]);
            if (hi < 0 || lo < 0) usage_error("OOP_RELAY_KEY must contain 32 hexadecimal digits");
            key[i] = (unsigned char)(hi << 4 | lo);
        }
    } else {
        random_bytes(key, sizeof key);
    }

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) { fputs("relay: cannot start Winsock\n", stderr); return 1; }
#endif
    sock = (int)socket(AF_INET, SOCK_DGRAM, 0);
    Ep me;
    memset(&me, 0, sizeof me);
    me.sin_family = AF_INET;
    me.sin_addr = listen_a;
    me.sin_port = htons((unsigned short)port);
    if (sock < 0 || bind(sock, (struct sockaddr *)&me, sizeof me)) { perror("relay: bind"); return 1; }

    char ip[64];
    inet_ntop(AF_INET, &adv_a, ip, sizeof ip);
    printf("Invite %s/", ip);
    for (int i = 0; i < 16; i++) printf("%02x", key[i]);
    printf("\n");
    fflush(stdout);

    for (;;) {
        unsigned char packet[1100];
        Ep from;
        socklen_t fl = sizeof from;
        int n = (int)recvfrom(sock, (char *)packet, sizeof packet, 0, (struct sockaddr *)&from, &fl);
        if (n < 0) {
            if (transient()) continue;
            perror("relay: recvfrom");
            return 1;
        }
        if (n < HEADER || memcmp(packet, "OOPR", 4) || packet[6] || packet[7]) continue;
        unsigned char diff = 0;   // constant-time token check
        for (int i = 0; i < 16; i++) diff |= (unsigned char)(packet[8 + i] ^ key[i]);
        if (diff) continue;
        int kind = packet[4], channel = packet[5];
        const unsigned char *payload = packet + HEADER;
        int plen = n - HEADER;
        double now = now_s();

        if (have_host && now - host_seen > TIMEOUT) forget_all();
        for (int i = 1; i <= PEERS; i++)
            if (clients[i].used && now - clients[i].heard > TIMEOUT) { budget_drop(&clients[i].addr); clients[i].used = 0; }

        int is_host = have_host && same(&from, &host);
        if (kind == REGISTER && channel == 0 && plen == 0 && (!have_host || is_host)) {
            host = from;
            have_host = 1;
            host_seen = now;
            if (permitted(&from, now, 650)) send_to(&from, ACK, 0, NULL, 0);
            continue;
        }
        if (is_host && kind == BYE && channel == 0 && plen == 0) { forget_all(); continue; }
        if (!have_host || plen < GAME_MIN || plen > GAME_MAX || memcmp(payload, "OOPN", 4)) continue;
        int message = payload[5];
        if (is_host && kind == HOST_DATA && channel >= 1 && channel <= PEERS && clients[channel].used) {
            if (permitted(&from, now, 650)) send_to(&clients[channel].addr, DATA, 0, payload, (size_t)plen);
            continue;
        }
        if (kind != DATA || channel || is_host) continue;
        int index = 0;
        for (int i = 1; i <= PEERS && !index; i++) if (clients[i].used && same(&clients[i].addr, &from)) index = i;
        if (!index && message == 1 && plen == GAME_MIN)
            for (int i = 1; i <= PEERS && !index; i++) if (!clients[i].used) index = i;
        if (index && permitted(&from, now, 80)) {
            clients[index].used = 1;
            clients[index].addr = from;
            clients[index].heard = now;
            send_to(&host, DATA, index, payload, (size_t)plen);
            if (message == 4 && plen == GAME_MIN) { clients[index].used = 0; budget_drop(&from); }
        }
    }
}
