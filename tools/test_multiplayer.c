// Start two muted production games and validate a shared city over UDP.
//   test_multiplayer GAME [--impaired | --relay] [--relay-bin PATH]
// --impaired puts a lossy, delayed link between the guest and the host; --relay goes through tools/relay.c's program
// (default: `relay` next to this program). run under a virtual display on a headless machine: xvfb-run -a test_multiplayer GAME
#include "testutil.h"
#include <libgen.h>
#include <limits.h>
#include <sys/stat.h>

// ---- the impaired link: forwards datagrams between the guest and the host with a delay, dropping every 23rd
enum { QMAX = 4096 };
typedef struct { double at; long order; struct sockaddr_in to; int len; unsigned char data[1200]; } Queued;

static void proxy(int sock, int server_port)
{
    static Queued q[QMAX];
    int nq = 0;
    struct sockaddr_in server = addr_of(server_port), peer;
    int have_peer = 0;
    long order = 0, counters[2] = { 0, 0 };
    for (;;) {
        double now = now_s();
        for (;;) {   // send what is due, earliest first
            int best = -1;
            for (int i = 0; i < nq; i++)
                if (q[i].at <= now && (best < 0 || q[i].at < q[best].at || (q[i].at == q[best].at && q[i].order < q[best].order))) best = i;
            if (best < 0) break;
            sendto(sock, q[best].data, (size_t)q[best].len, 0, (struct sockaddr *)&q[best].to, sizeof q[best].to);
            q[best] = q[--nq];
        }
        double wait = .02;
        for (int i = 0; i < nq; i++) if (q[i].at - now < wait) wait = q[i].at - now > 0 ? q[i].at - now : 0;
        struct pollfd f = { sock, POLLIN, 0 };
        if (poll(&f, 1, (int)(wait * 1000 + 0.999)) <= 0) continue;
        unsigned char buf[1200];
        struct sockaddr_in src;
        socklen_t sl = sizeof src;
        ssize_t n = recvfrom(sock, buf, sizeof buf, 0, (struct sockaddr *)&src, &sl);
        if (n < 0) continue;
        int side = src.sin_addr.s_addr == server.sin_addr.s_addr && src.sin_port == server.sin_port;
        if (!side) { peer = src; have_peer = 1; }
        if (!have_peer) continue;
        order++;
        long count = ++counters[side];
        if (count % 23 == 0) continue;
        double delay = .024 + (double)((count * 13) % 28) * .001;
        if (count % 13 == 0) delay += .061;
        if (nq < QMAX) {
            q[nq].at = now_s() + delay;
            q[nq].order = order;
            q[nq].to = side ? peer : server;
            q[nq].len = (int)n;
            memcpy(q[nq].data, buf, (size_t)n);
            nq++;
        }
    }
}

// OOP_TEST_SCALE=N multiplies the waits below, for slow machines (software rendering, busy CI)
static double scale(void)
{
    const char *e = getenv("OOP_TEST_SCALE");
    double v = e ? atof(e) : 1;
    return v > 0 ? v : 1;
}

// ---- logs
static char *read_all(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return calloc(1, 1);
    Text t = { 0 };
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) text_add(&t, buf, n);
    fclose(f);
    return t.p ? t.p : calloc(1, 1);
}

static void wait_text(Proc *p, const char *log, const char *text, double timeout)
{
    timeout *= scale();
    double end = now_s() + timeout;
    char *s = NULL;
    while (now_s() < end) {
        free(s);
        s = read_all(log);
        if (strstr(s, text)) { free(s); return; }
        if (!running(p)) fail(__FILE__, __LINE__, "the game exited before logging '%s'\n%s", text, s);
        sleep_s(.1);
    }
    fail(__FILE__, __LINE__, "Timed out waiting for %s\n%s", text, s ? s : "");
}

// every `net scene peers P traffic T rtt R buffer B` line with P == 1
typedef struct { long traffic, rtt, buffer; } Sample;
static int scenes(const char *log, Sample *out, int cap)
{
    static const char key[] = "net scene peers ";
    int n = 0;
    for (const char *p = log; (p = strstr(p, key)); p++) {
        const char *q = p + sizeof key - 1;
        char *e;
        long peers = strtol(q, &e, 10);
        if (e == q || strncmp(e, " traffic ", 9)) continue;
        q = e + 9;
        long traffic = strtol(q, &e, 10);
        if (e == q || strncmp(e, " rtt ", 5)) continue;
        q = e + 5;
        long rtt = strtol(q, &e, 10);
        if (e == q || strncmp(e, " buffer ", 8)) continue;
        q = e + 8;
        long buffer = strtol(q, &e, 10);
        if (e == q || peers != 1 || n >= cap) continue;
        out[n++] = (Sample){ traffic, rtt, buffer };
    }
    return n;
}

static void print_list(const long *v, int n)
{
    putchar('[');
    for (int i = 0; i < n; i++) printf(i ? ", %ld" : "%ld", v[i]);
    putchar(']');
}

static int cmp_long(const void *a, const void *b) { long x = *(const long *)a, y = *(const long *)b; return x < y ? -1 : x > y; }

static Proc running_procs[8];
static int nrunning;

static Proc launch(const char *game, const char *tmp, const char *name, char *const *options, int nopt, char **log_out)
{
    char log[512], inp[512];
    snprintf(log, sizeof log, "%s/%s.log", tmp, name);
    snprintf(inp, sizeof inp, "%s/%s.inp", tmp, name);
    char *argv[48];
    int n = 0;
    argv[n++] = (char *)game;
    static const char *const common[] = { "--hidden", "--fast", "--mute", "--size", "480x270", "--quality", "0", "--save-inputs" };
    for (size_t i = 0; i < sizeof common / sizeof *common; i++) argv[n++] = (char *)common[i];
    argv[n++] = inp;
    for (int i = 0; i < nopt; i++) argv[n++] = options[i];
    argv[n] = NULL;
    Proc p = spawn(argv, 0, log, 1, tmp, "OOP_NET_STATS=1");
    running_procs[nrunning++] = p;
    *log_out = strdup(log);
    return p;
}

int main(int argc, char **argv)
{
    const char *game_arg = NULL, *relay_bin = NULL;
    int impaired = 0, use_relay = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--impaired")) impaired = 1;
        else if (!strcmp(argv[i], "--relay")) use_relay = 1;
        else if (!strcmp(argv[i], "--relay-bin") && i + 1 < argc) relay_bin = argv[++i];
        else if (!game_arg) game_arg = argv[i];
        else { fprintf(stderr, "usage: test_multiplayer GAME [--impaired | --relay] [--relay-bin PATH]\n"); return 2; }
    }
    if (!game_arg) { fprintf(stderr, "usage: test_multiplayer GAME [--impaired | --relay] [--relay-bin PATH]\n"); return 2; }
    if (use_relay && impaired) { fprintf(stderr, "test_multiplayer: error: Choose one test path\n"); return 2; }
    char game[PATH_MAX], relay_path[PATH_MAX];
    CHECK(realpath(game_arg, game), "cannot find %s", game_arg);
    if (!relay_bin) {
        char self[PATH_MAX];
        snprintf(self, sizeof self, "%s", argv[0]);
        snprintf(relay_path, sizeof relay_path, "%s/relay", dirname(self));
        relay_bin = relay_path;
    }

    int host_port = free_port();
    int sock = udp_socket(1);
    int client_port = impaired ? bound_port(sock) : host_port;
    pid_t link = 0;
    if (impaired) {
        fflush(NULL);
        link = fork();
        CHECK(link >= 0, "fork");
        if (!link) { proxy(sock, host_port); _exit(0); }
    }

    char tmpl[PATH_MAX];
    const char *base = getenv("TMPDIR");
    snprintf(tmpl, sizeof tmpl, "%s/oop-net-XXXXXX", base && *base ? base : "/tmp");
    CHECK(mkdtemp(tmpl), "mkdtemp");

    char hp[16], cp[16], addr_dot[32];
    snprintf(hp, sizeof hp, "%d", host_port);
    snprintf(cp, sizeof cp, "%d", client_port);
    snprintf(addr_dot, sizeof addr_dot, "%s/", ADDRESS);

    char invite[256] = "";
    char *host_mode[2] = { "--host", NULL }, *guest_mode[3] = { "--join", ADDRESS, NULL };
    int host_modes = 1, guest_modes = 2;
    Proc relay = { 0 };
    if (use_relay) {
        char *rargv[] = { (char *)relay_bin, "--listen", ADDRESS, "--advertise", ADDRESS, "--port", hp, NULL };
        relay = spawn(rargv, P_OUT, NULL, 0, NULL, NULL);
        running_procs[nrunning++] = relay;
        char *line = read_line(&relay, 10);
        CHECK(!strncmp(line, "Invite ", 7), "relay said '%s'", line);
        snprintf(invite, sizeof invite, "%s", line + 7);
        CHECK(!strncmp(invite, addr_dot, strlen(addr_dot)), "unexpected invite %s", invite);
        host_mode[0] = "--host-relay"; host_mode[1] = invite; host_modes = 2;
        guest_mode[0] = "--join-relay"; guest_mode[1] = invite; guest_modes = 2;
    }

    char *hopts[8], *gopts[8];
    int nh = 0, ng = 0;
    for (int i = 0; i < host_modes; i++) hopts[nh++] = host_mode[i];
    hopts[nh++] = "--net-port"; hopts[nh++] = hp;
    for (int i = 0; i < guest_modes; i++) gopts[ng++] = guest_mode[i];
    gopts[ng++] = "--net-port"; gopts[ng++] = cp; gopts[ng++] = "--seconds"; gopts[ng++] = "7";

    char *hlog, *glog;
    Proc host = launch(game, tmpl, "host", hopts, nh, &hlog);
    wait_text(&host, hlog, "net roster 01 slot 0", 35);
    Proc guest = launch(game, tmpl, "guest", gopts, ng, &glog);
    wait_text(&guest, glog, "net scene peers 1 traffic", 35);
    int rc = wait_for(&guest, 35 * scale());
    CHECK(rc == 0, "guest exited with %d\n%s", rc, read_all(glog));
    wait_text(&host, hlog, "net scene peers 1 traffic", 35);

    static Sample hs[512], gs[512];
    int nhs = scenes(read_all(hlog), hs, 512), ngs = scenes(read_all(glog), gs, 512);
    CHECK(ngs >= 3, "only %d guest samples\n%s", ngs, read_all(glog));
    long host_traffic[512];
    int nht = 0;
    for (int i = 0; i < nhs; i++) {   // the set of host traffic values >= 15
        if (hs[i].traffic < 15) continue;
        int dup = 0;
        for (int k = 0; k < nht; k++) dup |= host_traffic[k] == hs[i].traffic;
        if (!dup) host_traffic[nht++] = hs[i].traffic;
    }
    int match = 0;
    for (int i = 0; i < ngs && !match; i++)
        for (int k = 0; k < nht; k++) match |= gs[i].traffic == host_traffic[k];
    CHECK(match, "guest and host never saw the same traffic count\n%s\n%s", read_all(hlog), read_all(glog));
    long rtt[512], delay[512], min_rtt = 0;
    int nr = 0, nd = 0;
    for (int i = 0; i < ngs; i++) {
        if (gs[i].rtt) { rtt[nr++] = gs[i].rtt; if (nr == 1 || gs[i].rtt < min_rtt) min_rtt = gs[i].rtt; }
        delay[nd++] = gs[i].buffer;
    }
    if (impaired) CHECK(nr && min_rtt > 40, "the impaired link should show an RTT above 40 ms\n%s", read_all(glog));
    qsort(host_traffic, (size_t)nht, sizeof(long), cmp_long);
    printf("%s connection: traffic ", use_relay ? "Relayed" : impaired ? "Impaired" : "Direct");
    print_list(host_traffic, nht);
    printf(", RTT ");
    print_list(rtt, nr);
    printf(", interpolation ");
    print_list(delay, nd);
    printf(" ms.\n");

    for (int i = nrunning - 1; i >= 0; i--) terminate(&running_procs[i]);
    if (link) { kill(link, SIGTERM); waitpid(link, NULL, 0); }
    close(sock);
    remove_tree(tmpl);
    return 0;
}
