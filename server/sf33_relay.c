/* Standalone online lobby, room-code matchmaking, hole-punch coordinator,
 * and UDP relay server for SF33RDSXBRecompo.
 *
 * Uses only raw sockets and IP literal parsing (no getaddrinfo) so static
 * Linux ARM builds for Raspberry Pi 3B have no glibc NSS dependencies. */

#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "port/relay_wire.h"
#include "port/net_wire.h"

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define SOCK_NONE INVALID_SOCKET
#define sock_close closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int sock_t;
#define SOCK_NONE (-1)
#define sock_close close
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SERVER_VERSION "1.23"
#define DEFAULT_MAX_ROOMS 256
#define MAX_ROOMS_CAP 4096
#define ROOM_WAIT_MS 15000u
#define ROOM_PLAY_MS 30000u
#define REMATCH_WINDOW_MS 5000u
#define RL_SLOTS 64
#define RL_BURST 12u
#define RL_REFILL_MS 250u

enum {
    ROOM_EMPTY = 0,
    ROOM_WAITING = 1,
    ROOM_PAIRED = 2
};

typedef struct Room {
    int state;
    char code[RELAY_CODE_LEN];
    uint8_t flags;
    uint32_t compat;
    uint32_t session_id;
    uint32_t host_token;
    uint32_t guest_token;
    uint32_t host_nonce;
    uint32_t guest_nonce;
    struct sockaddr_storage host_addr;
    socklen_t host_addr_n;
    struct sockaddr_storage guest_addr;
    socklen_t guest_addr_n;
    uint64_t created_ms;
    uint64_t matched_ms;
    uint64_t last_active_ms;
} Room;

typedef struct IpRateSlot {
    int used;
    uint8_t ip16[16];
    uint64_t last_seen_ms;
    SfNetRateLimit rl;
} IpRateSlot;

static volatile int g_running = 1;
static int g_quiet = 0;
static uint64_t g_rng_state = 0;

#ifndef _WIN32
static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
}
#endif

static uint64_t now_ms(void)
{
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
#endif
}

static uint64_t splitmix64(uint64_t x)
{
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static void rng_seed(void)
{
    uint64_t seed = now_ms() ^ (uint64_t)(uintptr_t)&seed;
#ifndef _WIN32
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        uint64_t buf = 0;
        if (read(fd, &buf, sizeof buf) == (ssize_t)sizeof buf) {
            seed ^= buf;
        }
        close(fd);
    }
    seed ^= (uint64_t)getpid() * 0xD6E8FEB86659FD93ull;
#else
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    seed ^= (uint64_t)li.QuadPart * 0xD6E8FEB86659FD93ull;
    seed ^= (uint64_t)GetCurrentProcessId() << 16;
#endif
    g_rng_state = splitmix64(seed);
    if (g_rng_state == 0) {
        g_rng_state = 0x123456789ABCDEF0ull;
    }
}

static uint32_t rng_u32(void)
{
    uint64_t z;
    g_rng_state += 0x9E3779B97F4A7C15ull;
    z = splitmix64(g_rng_state);
    return (uint32_t)(z >> 32) ^ (uint32_t)z;
}

static uint32_t rng_nonzero_u32(void)
{
    uint32_t v = rng_u32();
    return v ? v : 1u;
}

static int is_v4mapped(const uint8_t ip16[16])
{
    static const uint8_t k_prefix[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
    return memcmp(ip16, k_prefix, 12) == 0;
}

static int extract_ip16_port(const struct sockaddr_storage *sa, socklen_t n, uint8_t ip16[16], uint16_t *port,
                             uint8_t *af_out)
{
    if (!sa || n <= 0) {
        return -1;
    }
    if (sa->ss_family == AF_INET && n >= (socklen_t)sizeof(struct sockaddr_in)) {
        const struct sockaddr_in *a4 = (const struct sockaddr_in *)sa;
        memset(ip16, 0, 10);
        ip16[10] = 0xFF;
        ip16[11] = 0xFF;
        memcpy(ip16 + 12, &a4->sin_addr, 4);
        if (port) {
            *port = ntohs(a4->sin_port);
        }
        if (af_out) {
            *af_out = 4;
        }
        return 0;
    }
    if (sa->ss_family == AF_INET6 && n >= (socklen_t)sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *a6 = (const struct sockaddr_in6 *)sa;
        memcpy(ip16, &a6->sin6_addr, 16);
        if (port) {
            *port = ntohs(a6->sin6_port);
        }
        if (af_out) {
            *af_out = is_v4mapped(ip16) ? 4 : 6;
        }
        return 0;
    }
    return -1;
}

static int addr_equal(const struct sockaddr_storage *a, socklen_t a_n, const struct sockaddr_storage *b, socklen_t b_n)
{
    uint8_t ipa[16];
    uint8_t ipb[16];
    uint16_t pa = 0;
    uint16_t pb = 0;
    if (extract_ip16_port(a, a_n, ipa, &pa, NULL) != 0 ||
        extract_ip16_port(b, b_n, ipb, &pb, NULL) != 0) {
        return 0;
    }
    return pa == pb && memcmp(ipa, ipb, 16) == 0;
}

static void format_peer(const struct sockaddr_storage *sa, socklen_t n, char *out, size_t cap)
{
    uint8_t ip16[16];
    uint16_t port = 0;
    uint8_t af = 0;
    char ip_str[64] = "?";
    if (extract_ip16_port(sa, n, ip16, &port, &af) == 0) {
        if (af == 4) {
            struct in_addr a4;
            memcpy(&a4, ip16 + 12, 4);
            inet_ntop(AF_INET, &a4, ip_str, sizeof ip_str);
            snprintf(out, cap, "%s:%u", ip_str, (unsigned)port);
            return;
        }
        if (af == 6) {
            struct in6_addr a6;
            memcpy(&a6, ip16, 16);
            inet_ntop(AF_INET6, &a6, ip_str, sizeof ip_str);
            snprintf(out, cap, "[%s]:%u", ip_str, (unsigned)port);
            return;
        }
    }
    snprintf(out, cap, "?");
}

static void fill_peer_endpoint(const struct sockaddr_storage *sa, socklen_t n, uint8_t *af_out, uint16_t *port_out,
                               uint8_t ip_out[16])
{
    uint8_t ip16[16];
    uint16_t port = 0;
    uint8_t af = 0;
    memset(ip_out, 0, 16);
    if (extract_ip16_port(sa, n, ip16, &port, &af) != 0) {
        *af_out = 0;
        *port_out = 0;
        return;
    }
    *af_out = af;
    *port_out = port;
    if (af == 4) {
        memcpy(ip_out, ip16 + 12, 4);
    } else {
        memcpy(ip_out, ip16, 16);
    }
}

static int rate_allow(IpRateSlot slots[RL_SLOTS], const struct sockaddr_storage *sa, socklen_t n, uint64_t now)
{
    uint8_t ip16[16];
    int free_ix = -1;
    int oldest_ix = 0;
    int i;

    if (extract_ip16_port(sa, n, ip16, NULL, NULL) != 0) {
        return 0;
    }
    for (i = 0; i < RL_SLOTS; i++) {
        if (!slots[i].used) {
            if (free_ix < 0) {
                free_ix = i;
            }
            continue;
        }
        if (memcmp(slots[i].ip16, ip16, 16) == 0) {
            slots[i].last_seen_ms = now;
            return sf_net_rate_limit_allow(&slots[i].rl, now);
        }
        if (slots[i].last_seen_ms < slots[oldest_ix].last_seen_ms) {
            oldest_ix = i;
        }
    }
    i = (free_ix >= 0) ? free_ix : oldest_ix;
    slots[i].used = 1;
    memcpy(slots[i].ip16, ip16, 16);
    slots[i].last_seen_ms = now;
    sf_net_rate_limit_init(&slots[i].rl, RL_BURST, RL_REFILL_MS);
    return sf_net_rate_limit_allow(&slots[i].rl, now);
}

static void send_pkt(sock_t s, const SfRelayPacket *pkt, const struct sockaddr_storage *to, socklen_t to_n)
{
    uint8_t buf[RELAY_PACKET_MAX];
    int len = sf_relay_wire_encode(pkt, buf, sizeof buf);
    if (len > 0) {
        (void)sendto(s, (const char *)buf, len, 0, (const struct sockaddr *)to, to_n);
    }
}

static void send_err(sock_t s, uint32_t nonce, uint8_t err_code, const struct sockaddr_storage *to, socklen_t to_n)
{
    SfRelayPacket pkt;
    memset(&pkt, 0, sizeof pkt);
    pkt.type = RL_ERR;
    pkt.u.err.client_nonce = nonce;
    pkt.u.err.err_code = err_code;
    send_pkt(s, &pkt, to, to_n);
}

static void send_matched_one(sock_t s, const Room *r, int to_host)
{
    SfRelayPacket pkt;
    const struct sockaddr_storage *dest = to_host ? &r->host_addr : &r->guest_addr;
    socklen_t dest_n = to_host ? r->host_addr_n : r->guest_addr_n;
    const struct sockaddr_storage *peer = to_host ? &r->guest_addr : &r->host_addr;
    socklen_t peer_n = to_host ? r->guest_addr_n : r->host_addr_n;

    memset(&pkt, 0, sizeof pkt);
    pkt.type = RL_MATCHED;
    pkt.u.matched.session_id = r->session_id;
    pkt.u.matched.my_token = to_host ? r->host_token : r->guest_token;
    pkt.u.matched.peer_token = to_host ? r->guest_token : r->host_token;
    pkt.u.matched.role = to_host ? 0 : 1;
    fill_peer_endpoint(peer, peer_n, &pkt.u.matched.peer_af, &pkt.u.matched.peer_port, pkt.u.matched.peer_ip);
    send_pkt(s, &pkt, dest, dest_n);
}

static int find_room_by_code(const Room *rooms, int max_rooms, const char code[RELAY_CODE_LEN])
{
    int i;
    for (i = 0; i < max_rooms; i++) {
        if (rooms[i].state != ROOM_EMPTY && memcmp(rooms[i].code, code, RELAY_CODE_LEN) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_room_by_session(const Room *rooms, int max_rooms, uint32_t session_id)
{
    int i;
    if (session_id == 0) {
        return -1;
    }
    for (i = 0; i < max_rooms; i++) {
        if (rooms[i].state != ROOM_EMPTY && rooms[i].session_id == session_id) {
            return i;
        }
    }
    return -1;
}

static int gen_unique_code(const Room *rooms, int max_rooms, char out[RELAY_CODE_LEN])
{
    int attempt;
    for (attempt = 0; attempt < 64; attempt++) {
        sf_relay_format_code(rng_u32(), out);
        if (find_room_by_code(rooms, max_rooms, out) < 0) {
            return 0;
        }
    }
    return -1;
}

static uint32_t gen_unique_session(const Room *rooms, int max_rooms)
{
    int attempt;
    for (attempt = 0; attempt < 64; attempt++) {
        uint32_t sid = rng_nonzero_u32();
        if (find_room_by_session(rooms, max_rooms, sid) < 0) {
            return sid;
        }
    }
    return rng_nonzero_u32();
}

static sock_t open_server_socket(const char *bind_ip, int port)
{
    sock_t s = SOCK_NONE;
    int buf_sz = 262144;
    int want_v6 = 1;
    int have_v4_addr = 0;
    int have_v6_addr = 0;
    struct in_addr addr4;
    struct in6_addr addr6;
#ifdef _WIN32
    WSADATA w;
    u_long nb = 1;
    if (WSAStartup(MAKEWORD(2, 2), &w) != 0) {
        return SOCK_NONE;
    }
#endif
    memset(&addr4, 0, sizeof addr4);
    memset(&addr6, 0, sizeof addr6);

    if (bind_ip && bind_ip[0] && strcmp(bind_ip, "::") != 0) {
        if (inet_pton(AF_INET, bind_ip, &addr4) == 1) {
            want_v6 = 0;
            have_v4_addr = 1;
        } else if (inet_pton(AF_INET6, bind_ip, &addr6) == 1) {
            want_v6 = 1;
            have_v6_addr = 1;
        } else {
            fprintf(stderr, "sf33-relay: invalid bind IP literal: %s\n", bind_ip);
            return SOCK_NONE;
        }
    } else {
        addr6 = in6addr_any;
        have_v6_addr = 1;
    }

    if (want_v6 && have_v6_addr) {
        struct sockaddr_in6 a6;
        int off = 0;
        s = socket(AF_INET6, SOCK_DGRAM, 0);
        if (s != SOCK_NONE) {
            if (!bind_ip || !bind_ip[0] || strcmp(bind_ip, "::") == 0) {
                (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof off);
            }
            memset(&a6, 0, sizeof a6);
            a6.sin6_family = AF_INET6;
            a6.sin6_addr = addr6;
            a6.sin6_port = htons((uint16_t)port);
            if (bind(s, (struct sockaddr *)&a6, sizeof a6) != 0) {
                sock_close(s);
                s = SOCK_NONE;
            }
        }
    }

    if (s == SOCK_NONE && (have_v4_addr || !bind_ip || !bind_ip[0])) {
        struct sockaddr_in a4;
        s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s == SOCK_NONE) {
            return SOCK_NONE;
        }
        memset(&a4, 0, sizeof a4);
        a4.sin_family = AF_INET;
        if (have_v4_addr) {
            a4.sin_addr = addr4;
        } else {
            a4.sin_addr.s_addr = htonl(INADDR_ANY);
        }
        a4.sin_port = htons((uint16_t)port);
        if (bind(s, (struct sockaddr *)&a4, sizeof a4) != 0) {
            sock_close(s);
            return SOCK_NONE;
        }
    }

    if (s == SOCK_NONE) {
        return SOCK_NONE;
    }
    (void)setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&buf_sz, sizeof buf_sz);
    (void)setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&buf_sz, sizeof buf_sz);
#ifdef _WIN32
    ioctlsocket(s, FIONBIO, &nb);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
    return s;
}

static void expire_rooms(Room *rooms, int max_rooms, uint64_t now)
{
    int i;
    for (i = 0; i < max_rooms; i++) {
        uint64_t ttl;
        if (rooms[i].state == ROOM_EMPTY) {
            continue;
        }
        ttl = (rooms[i].state == ROOM_WAITING) ? ROOM_WAIT_MS : ROOM_PLAY_MS;
        if (now - rooms[i].last_active_ms > ttl) {
            if (!g_quiet) {
                fprintf(stdout, "room %.4s expired\n", rooms[i].code);
                fflush(stdout);
            }
            memset(&rooms[i], 0, sizeof rooms[i]);
        }
    }
}

static void handle_packet(sock_t s, Room *rooms, int max_rooms, IpRateSlot rl_slots[RL_SLOTS],
                          const uint8_t *buf, int len, const struct sockaddr_storage *from, socklen_t from_n,
                          uint64_t now)
{
    SfRelayPacket pkt;
    int rc;
    int idx;
    char peer_txt[80];

    rc = sf_relay_wire_decode(buf, (size_t)len, &pkt);
    if (rc == RELAY_WIRE_ERR_VERSION) {
        if (rate_allow(rl_slots, from, from_n, now)) {
            send_err(s, 0, RL_ERR_VERSION, from, from_n);
        }
        return;
    }
    if (rc != RELAY_WIRE_OK) {
        return;
    }

    switch (pkt.type) {
    case RL_HOST_REQ: {
        SfRelayPacket rep;
        int free_ix = -1;
        int i;
        if (!rate_allow(rl_slots, from, from_n, now)) {
            send_err(s, pkt.u.host_req.client_nonce, RL_ERR_RATE, from, from_n);
            return;
        }
        for (i = 0; i < max_rooms; i++) {
            if (rooms[i].state == ROOM_WAITING &&
                rooms[i].host_nonce == pkt.u.host_req.client_nonce &&
                addr_equal(&rooms[i].host_addr, rooms[i].host_addr_n, from, from_n)) {
                rooms[i].last_active_ms = now;
                memset(&rep, 0, sizeof rep);
                rep.type = RL_HOST_OK;
                rep.u.host_ok.client_nonce = rooms[i].host_nonce;
                rep.u.host_ok.session_id = rooms[i].session_id;
                rep.u.host_ok.token = rooms[i].host_token;
                memcpy(rep.u.host_ok.code, rooms[i].code, RELAY_CODE_LEN);
                send_pkt(s, &rep, from, from_n);
                return;
            }
            if (rooms[i].state == ROOM_EMPTY && free_ix < 0) {
                free_ix = i;
            }
        }
        if (free_ix < 0) {
            send_err(s, pkt.u.host_req.client_nonce, RL_ERR_FULL, from, from_n);
            return;
        }
        if (gen_unique_code(rooms, max_rooms, rooms[free_ix].code) != 0) {
            send_err(s, pkt.u.host_req.client_nonce, RL_ERR_FULL, from, from_n);
            return;
        }
        rooms[free_ix].state = ROOM_WAITING;
        rooms[free_ix].compat = pkt.u.host_req.compat;
        rooms[free_ix].flags = pkt.u.host_req.flags;
        rooms[free_ix].session_id = gen_unique_session(rooms, max_rooms);
        rooms[free_ix].host_token = rng_nonzero_u32();
        rooms[free_ix].guest_token = 0;
        rooms[free_ix].host_nonce = pkt.u.host_req.client_nonce;
        rooms[free_ix].guest_nonce = 0;
        memcpy(&rooms[free_ix].host_addr, from, (size_t)from_n);
        rooms[free_ix].host_addr_n = from_n;
        memset(&rooms[free_ix].guest_addr, 0, sizeof rooms[free_ix].guest_addr);
        rooms[free_ix].guest_addr_n = 0;
        rooms[free_ix].created_ms = now;
        rooms[free_ix].matched_ms = 0;
        rooms[free_ix].last_active_ms = now;

        memset(&rep, 0, sizeof rep);
        rep.type = RL_HOST_OK;
        rep.u.host_ok.client_nonce = rooms[free_ix].host_nonce;
        rep.u.host_ok.session_id = rooms[free_ix].session_id;
        rep.u.host_ok.token = rooms[free_ix].host_token;
        memcpy(rep.u.host_ok.code, rooms[free_ix].code, RELAY_CODE_LEN);
        send_pkt(s, &rep, from, from_n);

        if (!g_quiet) {
            format_peer(from, from_n, peer_txt, sizeof peer_txt);
            fprintf(stdout, "room %.4s opened by %s\n", rooms[free_ix].code, peer_txt);
            fflush(stdout);
        }
        break;
    }
    case RL_JOIN_REQ: {
        if (!rate_allow(rl_slots, from, from_n, now)) {
            send_err(s, pkt.u.join_req.client_nonce, RL_ERR_RATE, from, from_n);
            return;
        }
        idx = find_room_by_code(rooms, max_rooms, pkt.u.join_req.code);
        if (idx < 0) {
            send_err(s, pkt.u.join_req.client_nonce, RL_ERR_NOT_FOUND, from, from_n);
            return;
        }
        if (rooms[idx].compat != pkt.u.join_req.compat) {
            send_err(s, pkt.u.join_req.client_nonce, RL_ERR_COMPAT, from, from_n);
            return;
        }
        if (rooms[idx].state == ROOM_WAITING) {
            rooms[idx].state = ROOM_PAIRED;
            rooms[idx].guest_token = rng_nonzero_u32();
            rooms[idx].guest_nonce = pkt.u.join_req.client_nonce;
            memcpy(&rooms[idx].guest_addr, from, (size_t)from_n);
            rooms[idx].guest_addr_n = from_n;
            rooms[idx].matched_ms = now;
            rooms[idx].last_active_ms = now;
            send_matched_one(s, &rooms[idx], 1);
            send_matched_one(s, &rooms[idx], 0);
            if (!g_quiet) {
                format_peer(from, from_n, peer_txt, sizeof peer_txt);
                fprintf(stdout, "room %.4s paired with %s\n", rooms[idx].code, peer_txt);
                fflush(stdout);
            }
            return;
        }
        if (rooms[idx].state == ROOM_PAIRED &&
            rooms[idx].guest_nonce == pkt.u.join_req.client_nonce &&
            addr_equal(&rooms[idx].guest_addr, rooms[idx].guest_addr_n, from, from_n)) {
            rooms[idx].last_active_ms = now;
            send_matched_one(s, &rooms[idx], 1);
            send_matched_one(s, &rooms[idx], 0);
            return;
        }
        send_err(s, pkt.u.join_req.client_nonce, RL_ERR_FULL, from, from_n);
        break;
    }
    case RL_LIST_REQ: {
        SfRelayPacket rep;
        int i;
        if (!rate_allow(rl_slots, from, from_n, now)) {
            send_err(s, pkt.u.list_req.client_nonce, RL_ERR_RATE, from, from_n);
            return;
        }
        memset(&rep, 0, sizeof rep);
        rep.type = RL_LIST_RESP;
        rep.u.list_resp.client_nonce = pkt.u.list_req.client_nonce;
        for (i = 0; i < max_rooms && rep.u.list_resp.count < RELAY_LIST_MAX; i++) {
            uint64_t age_sec;
            if (rooms[i].state != ROOM_WAITING || !(rooms[i].flags & 1u)) {
                continue;
            }
            if (pkt.u.list_req.compat != 0 && rooms[i].compat != pkt.u.list_req.compat) {
                continue;
            }
            age_sec = (now - rooms[i].created_ms) / 1000ull;
            memcpy(rep.u.list_resp.entries[rep.u.list_resp.count].code, rooms[i].code, RELAY_CODE_LEN);
            rep.u.list_resp.entries[rep.u.list_resp.count].age_sec =
                age_sec > 65535ull ? 65535u : (uint16_t)age_sec;
            rep.u.list_resp.count++;
        }
        send_pkt(s, &rep, from, from_n);
        break;
    }
    case RL_KEEPALIVE:
        idx = find_room_by_session(rooms, max_rooms, pkt.u.session.session_id);
        if (idx < 0) {
            return;
        }
        if (pkt.u.session.token == rooms[idx].host_token && rooms[idx].host_token != 0) {
            memcpy(&rooms[idx].host_addr, from, (size_t)from_n);
            rooms[idx].host_addr_n = from_n;
            rooms[idx].last_active_ms = now;
            if (rooms[idx].state == ROOM_PAIRED && now - rooms[idx].matched_ms <= REMATCH_WINDOW_MS) {
                send_matched_one(s, &rooms[idx], 1);
            }
        } else if (rooms[idx].state == ROOM_PAIRED &&
                   pkt.u.session.token == rooms[idx].guest_token && rooms[idx].guest_token != 0) {
            memcpy(&rooms[idx].guest_addr, from, (size_t)from_n);
            rooms[idx].guest_addr_n = from_n;
            rooms[idx].last_active_ms = now;
            if (now - rooms[idx].matched_ms <= REMATCH_WINDOW_MS) {
                send_matched_one(s, &rooms[idx], 0);
            }
        }
        break;
    case RL_LEAVE:
        idx = find_room_by_session(rooms, max_rooms, pkt.u.session.session_id);
        if (idx < 0) {
            return;
        }
        if ((pkt.u.session.token == rooms[idx].host_token && rooms[idx].host_token != 0) ||
            (rooms[idx].state == ROOM_PAIRED && pkt.u.session.token == rooms[idx].guest_token &&
             rooms[idx].guest_token != 0)) {
            if (!g_quiet) {
                fprintf(stdout, "room %.4s closed\n", rooms[idx].code);
                fflush(stdout);
            }
            memset(&rooms[idx], 0, sizeof rooms[idx]);
        }
        break;
    case RL_DATA:
        idx = find_room_by_session(rooms, max_rooms, pkt.u.data.session_id);
        if (idx < 0 || rooms[idx].state != ROOM_PAIRED) {
            return;
        }
        if (pkt.u.data.token == rooms[idx].host_token && rooms[idx].host_token != 0) {
            memcpy(&rooms[idx].host_addr, from, (size_t)from_n);
            rooms[idx].host_addr_n = from_n;
            rooms[idx].last_active_ms = now;
            (void)sendto(s, (const char *)buf, len, 0, (const struct sockaddr *)&rooms[idx].guest_addr,
                         rooms[idx].guest_addr_n);
        } else if (pkt.u.data.token == rooms[idx].guest_token && rooms[idx].guest_token != 0) {
            memcpy(&rooms[idx].guest_addr, from, (size_t)from_n);
            rooms[idx].guest_addr_n = from_n;
            rooms[idx].last_active_ms = now;
            (void)sendto(s, (const char *)buf, len, 0, (const struct sockaddr *)&rooms[idx].host_addr,
                         rooms[idx].host_addr_n);
        }
        break;
    default:
        break;
    }
}

static void print_usage(const char *prog)
{
    printf("Usage: %s [options]\n"
           "  -p, --port <port>       UDP listen port (default %d or SF33_RELAY_PORT)\n"
           "  -b, --bind <ip>         Bind IP literal (default :: dual-stack or SF33_RELAY_BIND)\n"
           "  -m, --max-rooms <n>     Maximum active rooms, 1..%d (default %d)\n"
           "  -q, --quiet             Suppress room lifecycle logs\n"
           "  -v, --version           Print version and exit\n"
           "  -h, --help              Show this help text\n",
           prog, SF_RELAY_PORT, MAX_ROOMS_CAP, DEFAULT_MAX_ROOMS);
}

int main(int argc, char **argv)
{
    int port = SF_RELAY_PORT;
    const char *bind_ip = NULL;
    int max_rooms = DEFAULT_MAX_ROOMS;
    const char *env;
    sock_t s;
    Room *rooms;
    IpRateSlot *rl_slots;
    int i;

    if ((env = getenv("SF33_RELAY_PORT")) != NULL && env[0]) {
        port = atoi(env);
    }
    if ((env = getenv("SF33_RELAY_BIND")) != NULL && env[0]) {
        bind_ip = env;
    }
    if ((env = getenv("SF33_RELAY_MAX_ROOMS")) != NULL && env[0]) {
        max_rooms = atoi(env);
    }

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("sf33-relay %s\n", SERVER_VERSION);
            return 0;
        }
        if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "--quiet") == 0) {
            g_quiet = 1;
            continue;
        }
        if ((strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--port") == 0) && i + 1 < argc) {
            port = atoi(argv[++i]);
            continue;
        }
        if ((strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--bind") == 0) && i + 1 < argc) {
            bind_ip = argv[++i];
            continue;
        }
        if ((strcmp(argv[i], "-m") == 0 || strcmp(argv[i], "--max-rooms") == 0) && i + 1 < argc) {
            max_rooms = atoi(argv[++i]);
            continue;
        }
        fprintf(stderr, "sf33-relay: unknown or incomplete argument: %s\n", argv[i]);
        print_usage(argv[0]);
        return 1;
    }

    if (port <= 0 || port > 65535) {
        fprintf(stderr, "sf33-relay: invalid port %d\n", port);
        return 1;
    }
    if (max_rooms < 1 || max_rooms > MAX_ROOMS_CAP) {
        fprintf(stderr, "sf33-relay: max-rooms must be between 1 and %d\n", MAX_ROOMS_CAP);
        return 1;
    }

#ifndef _WIN32
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
#endif

    rng_seed();
    s = open_server_socket(bind_ip, port);
    if (s == SOCK_NONE) {
        fprintf(stderr, "sf33-relay: could not bind UDP port %d\n", port);
        return 1;
    }

    rooms = calloc((size_t)max_rooms, sizeof *rooms);
    rl_slots = calloc(RL_SLOTS, sizeof *rl_slots);
    if (!rooms || !rl_slots) {
        fprintf(stderr, "sf33-relay: out of memory\n");
        free(rooms);
        free(rl_slots);
        sock_close(s);
        return 1;
    }

    if (!g_quiet) {
        fprintf(stdout, "sf33-relay %s listening on UDP %s:%d (max %d rooms)\n",
                SERVER_VERSION, bind_ip && bind_ip[0] ? bind_ip : "[::]", port, max_rooms);
        fflush(stdout);
    }

    while (g_running) {
        fd_set rfds;
        struct timeval tv;
        uint64_t now;
        int rc;

        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        tv.tv_sec = 0;
        tv.tv_usec = 250000;
#ifdef _WIN32
        rc = select(0, &rfds, NULL, NULL, &tv);
#else
        rc = select((int)s + 1, &rfds, NULL, NULL, &tv);
#endif
        now = now_ms();

        if (rc > 0 && FD_ISSET(s, &rfds)) {
            for (;;) {
                uint8_t buf[RELAY_PACKET_MAX + 64];
                struct sockaddr_storage from;
                socklen_t from_n = sizeof from;
                int n = (int)recvfrom(s, (char *)buf, (int)sizeof buf, 0, (struct sockaddr *)&from, &from_n);
                if (n <= 0) {
                    break;
                }
                handle_packet(s, rooms, max_rooms, rl_slots, buf, n, &from, from_n, now);
            }
        }
        expire_rooms(rooms, max_rooms, now);
    }

    free(rooms);
    free(rl_slots);
    sock_close(s);
    return 0;
}
