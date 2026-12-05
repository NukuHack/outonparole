// Exercise the internal UDP probe against local peers only.   usage: net_test PROBE_EXE
// (PROBE_EXE is net_probe built from tools/net_probe.c + tools/net_session.c)
#include "testutil.h"

static unsigned char *packet(unsigned char out[20], int version, int kind, uint32_t player, uint32_t value, uint32_t session)
{
    memcpy(out, "OOPN", 4);
    out[4] = (unsigned char)version;
    out[5] = (unsigned char)kind;
    out[6] = out[7] = 0;
    put32(out + 8, session);
    put32(out + 12, player);
    put32(out + 16, value);
    return out;
}

static const char *EXE;

static int join(const char *host, int number, Text *out, Text *err)
{
    char num[16];
    snprintf(num, sizeof num, "%d", number);
    char *argv[] = { (char *)EXE, "join", (char *)host, num, NULL };
    return run_capture(argv, 8, out, err);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2, "usage: net_test PROBE_EXE");
    EXE = argv[1];
    unsigned char a[20], b[20], resp[128];

    // ---- legacy version is refused, a port conflict is reported, a join succeeds and both sides agree
    int listen_port = free_port();
    char lp[16];
    snprintf(lp, sizeof lp, "%d", listen_port);
    char *host_argv[] = { (char *)EXE, "host", lp, NULL };
    Proc host = spawn(host_argv, P_OUT | P_ERR, NULL, 0, NULL, NULL);
    int probe = udp_socket(0), ok = 0;
    for (int i = 0; i < 8 && !ok; i++) {
        send_to(probe, "OOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPNOOPN", 80, listen_port);
        send_to(probe, packet(a, 1, 1, 37829, 0, 0), 20, listen_port);
        ssize_t n = recv_for(probe, resp, sizeof resp, .15);
        if (n < 0) { sleep_s(.05); continue; }
        CHECK(n == 20 && !memcmp(resp, packet(b, 2, 6, 37829, 4, 0), 20), "unexpected reply to the legacy version");
        ok = 1;
    }
    CHECK(ok, "Host did not reject the legacy version");
    close(probe);

    Text co = { 0 }, ce = { 0 };
    char *conflict_argv[] = { (char *)EXE, "host", lp, NULL };
    int rc = run_capture(conflict_argv, 3, &co, &ce);
    CHECK(rc == 1 && contains(text_str(&ce), "Port already in use"), "port conflict: rc=%d stderr=%s", rc, text_str(&ce));

    Text jo = { 0 }, je = { 0 }, ho = { 0 }, he = { 0 };
    int client_rc = join(ADDRESS, listen_port, &jo, &je);
    CHECK(communicate(&host, 7, &ho, &he) == 0, "host did not exit");
    CHECK(host.status == 0 && client_rc == 0, "host rc=%d client rc=%d\nhost: %s\nclient: %s %s", host.status, client_rc,
          text_str(&ho), text_str(&jo), text_str(&je));
    char *l1 = first_line(text_str(&jo)), *l2 = first_line(text_str(&ho));
    CHECK(!strcmp(l1, l2), "session lines differ: '%s' vs '%s'", l1, l2);
    CHECK(contains(text_str(&jo), "RTT ") && contains(text_str(&ho), "Disconnected"), "client: %s\nhost: %s", text_str(&jo), text_str(&ho));
    terminate(&host);

    // ---- bad address, and a host that never answers
    Text io = { 0 }, ie = { 0 };
    rc = join("bad-address", free_port(), &io, &ie);
    CHECK(rc == 1 && contains(text_str(&ie), "Invalid IPv4"), "bad address: rc=%d stderr=%s", rc, text_str(&ie));
    int silent = udp_socket(1);
    Text so = { 0 }, se = { 0 };
    rc = join(ADDRESS, bound_port(silent), &so, &se);
    CHECK(rc == 1 && contains(text_str(&so), "Timed out"), "silent host: rc=%d stdout=%s", rc, text_str(&so));
    close(silent);

    // ---- a busy host, heartbeats, stale heartbeats and leaving
    listen_port = free_port();
    snprintf(lp, sizeof lp, "%d", listen_port);
    char *host2_argv[] = { (char *)EXE, "host", lp, NULL };
    Proc host2 = spawn(host2_argv, P_OUT, NULL, 0, NULL, NULL);
    int first = udp_socket(0), second = udp_socket(0);
    unsigned char accept[128];
    ok = 0;
    for (int i = 0; i < 8 && !ok; i++) {
        send_to(first, packet(a, 2, 1, 1234, 0, 0), 20, listen_port);
        ssize_t n = recv_for(first, accept, sizeof accept, .15);
        if (n < 0) { sleep_s(.05); continue; }
        CHECK(n == 20, "accept length %zd", n);
        ok = 1;
    }
    CHECK(ok, "Host did not accept the first peer");
    uint32_t session = get32(accept + 8);
    CHECK(session && !memcmp(accept, packet(b, 2, 2, 1234, 0, session), 20), "accept packet mismatch");
    send_to(second, packet(a, 2, 1, 3456, 0, 0), 20, listen_port);
    ssize_t n = recv_for(second, resp, sizeof resp, .75);
    CHECK(n == 20 && !memcmp(resp, packet(b, 2, 6, 3456, 5, 0), 20), "second peer should get 'busy'");
    sleep_s(.30);
    send_to(first, packet(a, 2, 3, 1234, 1000, session), 20, listen_port);
    n = recv_for(first, resp, sizeof resp, .15);
    CHECK(n == 20 && !memcmp(resp, packet(b, 2, 4, 1234, 1000, session), 20), "heartbeat was not answered");
    sleep_s(.30);
    send_to(first, packet(a, 2, 3, 1234, 1000, session), 20, listen_port);
    send_to(first, packet(a, 2, 3, 1234, 999, session), 20, listen_port);
    n = recv_for(first, resp, sizeof resp, .15);
    CHECK(n < 0, "Host answered stale heartbeat");
    send_to(first, packet(a, 2, 5, 1234, 0, session), 20, listen_port);
    CHECK(wait_for(&host2, 2) == 0, "host did not exit after the peer left");
    terminate(&host2);
    close(first);
    close(second);

    puts("UDP loopback, latency, disconnect, version, busy host, stale heartbeat, malformed length, port conflict, and timeout passed.");
    return 0;
}
