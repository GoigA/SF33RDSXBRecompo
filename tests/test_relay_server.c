#define _POSIX_C_SOURCE 200809L

#include "port/relay_wire.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef SF_RELAY_BIN
#define SF_RELAY_BIN "./sf33-relay"
#endif

static int s_fail;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "fail: %s\n", msg);
        s_fail = 1;
    }
}

static void sleep_ms(int ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static int pick_free_udp_port(void)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a;
    socklen_t n = sizeof a;
    int port = 39135;
    if (s < 0) {
        return port;
    }
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (bind(s, (struct sockaddr *)&a, sizeof a) == 0 && getsockname(s, (struct sockaddr *)&a, &n) == 0) {
        port = ntohs(a.sin_port);
    }
    close(s);
    return port;
}

static int make_client_sock(int port, struct sockaddr_in *srv_out)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct timeval tv;
    if (s < 0) {
        return -1;
    }
    tv.tv_sec = 0;
    tv.tv_usec = 200000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    memset(srv_out, 0, sizeof *srv_out);
    srv_out->sin_family = AF_INET;
    srv_out->sin_port = htons((uint16_t)port);
    srv_out->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return s;
}

static int send_relay(int s, const struct sockaddr_in *to, const SfRelayPacket *pkt)
{
    uint8_t buf[RELAY_PACKET_MAX];
    int len = sf_relay_wire_encode(pkt, buf, sizeof buf);
    if (len <= 0) {
        return -1;
    }
    return sendto(s, buf, (size_t)len, 0, (const struct sockaddr *)to, sizeof *to) == (ssize_t)len ? 0 : -1;
}

static int recv_relay(int s, SfRelayPacket *out, uint8_t raw[RELAY_PACKET_MAX])
{
    int n = (int)recvfrom(s, raw, RELAY_PACKET_MAX, 0, NULL, NULL);
    if (n <= 0) {
        return -1;
    }
    return sf_relay_wire_decode(raw, (size_t)n, out) == RELAY_WIRE_OK ? 0 : -1;
}

static int pick_free_tcp_port(void)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    socklen_t n = sizeof a;
    int port = 39136;
    if (s < 0) {
        return port;
    }
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (bind(s, (struct sockaddr *)&a, sizeof a) == 0 && getsockname(s, (struct sockaddr *)&a, &n) == 0) {
        port = ntohs(a.sin_port);
    }
    close(s);
    return port;
}

static int http_get_stats(int port, char *out, size_t cap)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    struct timeval tv;
    static const char k_req[] = "GET /stats.json HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    size_t got = 0;
    if (s < 0) {
        return -1;
    }
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) {
        close(s);
        return -1;
    }
    if (send(s, k_req, sizeof(k_req) - 1, 0) <= 0) {
        close(s);
        return -1;
    }
    while (got + 1 < cap) {
        ssize_t n = recv(s, out + got, cap - 1 - got, 0);
        if (n <= 0) {
            break;
        }
        got += (size_t)n;
    }
    out[got] = '\0';
    close(s);
    return got > 0 ? 0 : -1;
}

int main(void)
{
    int port = pick_free_udp_port();
    int http_port = pick_free_tcp_port();
    char port_str[16];
    char http_str[16];
    char stats_path[128];
    char http_buf[4096];
    pid_t pid;
    struct sockaddr_in srv;
    int s_host = -1;
    int s_guest = -1;
    uint8_t raw[RELAY_PACKET_MAX];
    SfRelayPacket pkt;
    SfRelayPacket rep;
    char room_code[4];
    uint32_t session_id = 0;
    uint32_t host_token = 0;
    uint32_t guest_token = 0;
    int i;
    int ok = 0;
    int status = 0;

    snprintf(port_str, sizeof port_str, "%d", port);
    snprintf(http_str, sizeof http_str, "%d", http_port);
    snprintf(stats_path, sizeof stats_path, "/tmp/sf33_test_stats_%ld.dat", (long)getpid());
    unlink(stats_path);
    pid = fork();
    if (pid < 0) {
        fprintf(stderr, "fork failed\n");
        return 1;
    }
    if (pid == 0) {
        execl(SF_RELAY_BIN, SF_RELAY_BIN, "-b", "127.0.0.1", "-p", port_str, "-H", http_str, "-s", stats_path, "-q",
              (char *)NULL);
        _exit(127);
    }

    s_host = make_client_sock(port, &srv);
    s_guest = make_client_sock(port, &srv);
    expect(s_host >= 0 && s_guest >= 0, "client sockets");

    /* Wait briefly for sf33-relay to bind its UDP port and answer RL_HOST_REQ. */
    for (i = 0; i < 20; i++) {
        memset(&pkt, 0, sizeof pkt);
        pkt.type = RL_HOST_REQ;
        pkt.u.host_req.compat = 0xABCD1234u;
        pkt.u.host_req.flags = 1;
        pkt.u.host_req.client_nonce = 0x10101010u;
        send_relay(s_host, &srv, &pkt);
        if (recv_relay(s_host, &rep, raw) == 0 && rep.type == RL_HOST_OK) {
            ok = 1;
            break;
        }
        sleep_ms(50);
    }
    expect(ok, "host received RL_HOST_OK");
    if (ok) {
        expect(rep.u.host_ok.client_nonce == 0x10101010u, "host_ok nonce");
        expect(rep.u.host_ok.session_id != 0 && rep.u.host_ok.token != 0, "host_ok session/token");
        session_id = rep.u.host_ok.session_id;
        host_token = rep.u.host_ok.token;
        memcpy(room_code, rep.u.host_ok.code, RELAY_CODE_LEN);
    }

    /* Guest lists rooms and finds the host's room. */
    memset(&pkt, 0, sizeof pkt);
    pkt.type = RL_LIST_REQ;
    pkt.u.list_req.compat = 0xABCD1234u;
    pkt.u.list_req.client_nonce = 0x20202020u;
    expect(send_relay(s_guest, &srv, &pkt) == 0, "send RL_LIST_REQ");
    expect(recv_relay(s_guest, &rep, raw) == 0 && rep.type == RL_LIST_RESP, "recv RL_LIST_RESP");
    expect(rep.u.list_resp.count == 1 && memcmp(rep.u.list_resp.entries[0].code, room_code, 4) == 0,
           "list contains hosted room");

    /* Joining with wrong compat must return RL_ERR_COMPAT. */
    memset(&pkt, 0, sizeof pkt);
    pkt.type = RL_JOIN_REQ;
    pkt.u.join_req.compat = 0x00009999u;
    memcpy(pkt.u.join_req.code, room_code, RELAY_CODE_LEN);
    pkt.u.join_req.client_nonce = 0x30303030u;
    expect(send_relay(s_guest, &srv, &pkt) == 0, "send bad compat join");
    expect(recv_relay(s_guest, &rep, raw) == 0 && rep.type == RL_ERR && rep.u.err.err_code == RL_ERR_COMPAT,
           "bad compat rejected");

    /* Joining with valid compat pairs both peers. */
    memset(&pkt, 0, sizeof pkt);
    pkt.type = RL_JOIN_REQ;
    pkt.u.join_req.compat = 0xABCD1234u;
    memcpy(pkt.u.join_req.code, room_code, RELAY_CODE_LEN);
    pkt.u.join_req.client_nonce = 0x40404040u;
    expect(send_relay(s_guest, &srv, &pkt) == 0, "send valid join");

    expect(recv_relay(s_host, &rep, raw) == 0 && rep.type == RL_MATCHED && rep.u.matched.role == 0,
           "host received RL_MATCHED");
    expect(rep.u.matched.session_id == session_id && rep.u.matched.my_token == host_token,
           "host matched identity");

    expect(recv_relay(s_guest, &rep, raw) == 0 && rep.type == RL_MATCHED && rep.u.matched.role == 1,
           "guest received RL_MATCHED");
    guest_token = rep.u.matched.my_token;
    expect(rep.u.matched.session_id == session_id && rep.u.matched.peer_token == host_token,
           "guest matched identity");

    /* Bidirectional RL_DATA forwarding */
    {
        static const uint8_t k_msg1[5] = { 0x53, 0x33, 0x4E, 0x50, 0x01 };
        static const uint8_t k_msg2[6] = { 0x53, 0x33, 0x4E, 0x50, 0x02, 0x7F };

        memset(&pkt, 0, sizeof pkt);
        pkt.type = RL_DATA;
        pkt.u.data.session_id = session_id;
        pkt.u.data.token = host_token;
        pkt.u.data.payload = k_msg1;
        pkt.u.data.payload_len = sizeof k_msg1;
        expect(send_relay(s_host, &srv, &pkt) == 0, "host send RL_DATA");
        expect(recv_relay(s_guest, &rep, raw) == 0 && rep.type == RL_DATA &&
                   rep.u.data.token == host_token && rep.u.data.payload_len == sizeof k_msg1 &&
                   memcmp(rep.u.data.payload, k_msg1, sizeof k_msg1) == 0,
               "guest received forwarded RL_DATA");

        memset(&pkt, 0, sizeof pkt);
        pkt.type = RL_DATA;
        pkt.u.data.session_id = session_id;
        pkt.u.data.token = guest_token;
        pkt.u.data.payload = k_msg2;
        pkt.u.data.payload_len = sizeof k_msg2;
        expect(send_relay(s_guest, &srv, &pkt) == 0, "guest send RL_DATA");
        expect(recv_relay(s_host, &rep, raw) == 0 && rep.type == RL_DATA &&
                   rep.u.data.token == guest_token && rep.u.data.payload_len == sizeof k_msg2 &&
                   memcmp(rep.u.data.payload, k_msg2, sizeof k_msg2) == 0,
               "host received forwarded RL_DATA");
    }

    /* Leave cleans up room immediately. */
    memset(&pkt, 0, sizeof pkt);
    pkt.type = RL_LEAVE;
    pkt.u.session.session_id = session_id;
    pkt.u.session.token = host_token;
    expect(send_relay(s_host, &srv, &pkt) == 0, "send RL_LEAVE");

    memset(&pkt, 0, sizeof pkt);
    pkt.type = RL_LIST_REQ;
    pkt.u.list_req.compat = 0;
    pkt.u.list_req.client_nonce = 0x50505050u;
    expect(send_relay(s_guest, &srv, &pkt) == 0, "list after leave");
    expect(recv_relay(s_guest, &rep, raw) == 0 && rep.type == RL_LIST_RESP && rep.u.list_resp.count == 0,
           "room removed after RL_LEAVE");

    expect(http_get_stats(http_port, http_buf, sizeof http_buf) == 0, "http GET /stats.json");
    expect(strstr(http_buf, "200 OK") != NULL, "stats endpoint returns 200 OK");
    expect(strstr(http_buf, "\"total_rooms_opened\": 1") != NULL, "stats counts opened room");
    expect(strstr(http_buf, "\"total_matches_paired\": 1") != NULL, "stats counts paired match");
    expect(strstr(http_buf, "\"total_relayed_matches\": 1") != NULL, "stats counts relayed match");
    expect(strstr(http_buf, "\"unique_match_players\": 1") != NULL, "stats counts unique match player IP");

    close(s_host);
    close(s_guest);
    kill(pid, SIGTERM);
    waitpid(pid, &status, 0);
    {
        FILE *sf = fopen(stats_path, "rb");
        expect(sf != NULL, "stats file persisted on shutdown");
        if (sf) {
            fclose(sf);
        }
        unlink(stats_path);
    }
    return s_fail ? 1 : 0;
}
