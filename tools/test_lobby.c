// Exercise the production lobby transport over localhost.   usage: test_lobby LOBBY_EXE
// (LOBBY_EXE is built from src/netplay.c + tools/net_lobby_probe.c)
#include "testutil.h"

enum { HDR = 20 };
typedef struct { int slot; uint32_t session, token, value; int plen; unsigned char payload[1200]; } Msg;

static void datagram(unsigned char *out, int kind, uint32_t token, int slot, uint32_t session, uint32_t value, int version)
{
    memcpy(out, "OOPN", 4);
    out[4] = (unsigned char)version;
    out[5] = (unsigned char)kind;
    out[6] = (unsigned char)slot;
    out[7] = 0;
    put32(out + 8, session);
    put32(out + 12, token);
    put32(out + 16, value);
}

// the next message of kind `wanted` within a second; anything else is skipped
static Msg expect(int sock, int wanted)
{
    double end = now_s() + 1;
    unsigned char data[1200];
    while (now_s() < end) {
        ssize_t n = recv_for(sock, data, sizeof data, end - now_s());
        CHECK(n >= 0, "timed out waiting for message %d", wanted);
        CHECK(n >= HDR, "short datagram");
        if (data[5] != wanted) continue;
        Msg m = { data[6], get32(data + 8), get32(data + 12), get32(data + 16), (int)n - HDR, { 0 } };
        memcpy(m.payload, data + HDR, (size_t)n - HDR);
        return m;
    }
    CHECK(0, "Missing message %d", wanted);
    return (Msg){ 0 };
}

static int port;

static Msg connect_peer(int sock, uint32_t token, int expected, int version)
{
    unsigned char d[HDR];
    datagram(d, 1, token, 0, 0, 1, version);
    send_to(sock, d, HDR, port);
    return expect(sock, expected);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2, "usage: test_lobby LOBBY_EXE");
    port = free_port();
    int peers[8];
    for (int i = 0; i < 8; i++) peers[i] = udp_socket(0);
    char pn[16];
    snprintf(pn, sizeof pn, "%d", port);
    char *host_argv[] = { argv[1], pn, NULL };
    Proc host = spawn(host_argv, P_OUT, NULL, 0, NULL, NULL);
    char *line = read_line(&host, 10);
    CHECK(!strcmp(line, "ready"), "host said '%s'", line);

    Msg seats[7];
    for (int i = 0; i < 7; i++) seats[i] = connect_peer(peers[i], 100 + (uint32_t)i, 2, 3);
    for (int i = 0; i < 7; i++) CHECK(seats[i].slot == i + 1, "seat %d got slot %d", i, seats[i].slot);
    for (int i = 0; i < 7; i++) {
        Msg roster = expect(peers[i], 16);
        while (roster.value != 255) roster = expect(peers[i], 16);
        CHECK(roster.session == seats[0].session, "roster session");
        CHECK(roster.plen == 4 && !memcmp(roster.payload, "\1\2\3\4", 4), "roster payload");
        unsigned char d[HDR + 4];
        datagram(d, 17, 100 + (uint32_t)i, i + 1, seats[0].session, 0, 3);
        d[HDR] = (unsigned char)i; d[HDR + 1] = 1; d[HDR + 2] = 2; d[HDR + 3] = 3;
        send_to(peers[i], d, sizeof d, port);
        Msg echo = expect(peers[i], 18);
        unsigned char want[4] = { (unsigned char)i, 1, 2, 3 };
        CHECK(echo.plen == 4 && !memcmp(echo.payload, want, 4), "payload echo");
    }
    CHECK(connect_peer(peers[7], 123, 3, 3).value == 3, "eighth peer should find the lobby full");
    unsigned char leave[HDR];
    datagram(leave, 4, seats[0].token, seats[0].slot, seats[0].session, 0, 3);
    send_to(peers[0], leave, HDR, port);
    sleep_s(.14);
    CHECK(connect_peer(peers[7], 123, 2, 3).slot == 1, "the freed slot should be reused");
    sleep_s(.14);
    CHECK(connect_peer(peers[0], 555, 3, 2).value == 1, "an old version should be refused");
    puts("8/8 roster, payload echo, full lobby, version mismatch, leave and slot reuse passed.");
    terminate(&host);
    for (int i = 0; i < 8; i++) close(peers[i]);
    return 0;
}
