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
#include <time.h>

#define SERVER_VERSION "1.26"
#define DEFAULT_MAX_ROOMS 256
#define MAX_ROOMS_CAP 4096
#define ROOM_WAIT_MS 15000u
#define ROOM_PLAY_MS 30000u
#define REMATCH_WINDOW_MS 5000u
#define RL_SLOTS 64
#define RL_BURST 12u
#define RL_REFILL_MS 250u

#define STATS_MAGIC 0x53334653u /* "SF3S" */
#define STATS_VERSION 1u
#define STATS_PLAYER_SLOTS 4096
#define STATS_FLUSH_MS 60000u
#define STATS_FLAG_ONLINE 1u
#define STATS_FLAG_HOSTED 2u
#define STATS_FLAG_MATCHED 4u
#define HTTP_MAX_CLIENTS 4
#define HTTP_IDLE_MS 2000u

enum {
    ROOM_EMPTY = 0,
    ROOM_WAITING = 1,
    ROOM_PAIRED = 2
};

typedef struct Room {
    int state;
    char code[RELAY_CODE_LEN];
    uint8_t flags;
    uint8_t relayed_counted;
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

typedef struct PlayerSeen {
    uint64_t hash;
    int64_t last_seen_unix;
    uint32_t flags;
    uint32_t pad;
} PlayerSeen;

typedef struct StatsDisk {
    uint32_t magic;
    uint32_t version;
    uint64_t ip_salt;
    int64_t since_unix;
    int64_t last_match_unix;
    uint64_t total_unique_online;
    uint64_t total_unique_match_players;
    uint64_t total_rooms_opened;
    uint64_t total_matches_paired;
    uint64_t total_relayed_matches;
    uint64_t total_relayed_packets;
    PlayerSeen players[STATS_PLAYER_SLOTS];
} StatsDisk;

typedef struct RelayStats {
    StatsDisk disk;
    const char *path;
    int dirty;
    uint64_t start_ms;
    uint64_t last_flush_ms;
} RelayStats;

typedef struct HttpClient {
    sock_t fd;
    uint64_t open_ms;
    char req[1024];
    int req_n;
} HttpClient;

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

static const char *fmt_u64(uint64_t v, char out[24])
{
    char tmp[24];
    int n = 0;
    int i;
    if (v == 0) {
        out[0] = '0';
        out[1] = '\0';
        return out;
    }
    while (v > 0 && n < 23) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0; i < n; i++) {
        out[i] = tmp[n - 1 - i];
    }
    out[n] = '\0';
    return out;
}

static void fmt_uptime(uint64_t sec, char out[32])
{
    uint64_t d = sec / 86400u;
    uint64_t h = (sec % 86400u) / 3600u;
    uint64_t m = (sec % 3600u) / 60u;
    uint64_t s = sec % 60u;
    char bd[24];
    char bh[24];
    char bm[24];
    char bs[24];
    if (d > 0) {
        snprintf(out, 32, "%sd %sh %sm", fmt_u64(d, bd), fmt_u64(h, bh), fmt_u64(m, bm));
    } else if (h > 0) {
        snprintf(out, 32, "%sh %sm", fmt_u64(h, bh), fmt_u64(m, bm));
    } else if (m > 0) {
        snprintf(out, 32, "%sm %ss", fmt_u64(m, bm), fmt_u64(s, bs));
    } else {
        snprintf(out, 32, "%ss", fmt_u64(s, bs));
    }
}

static void set_nonblock(sock_t s)
{
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
}

static uint64_t read_u64_le(const uint8_t p[8])
{
    uint64_t v = 0;
    int i;
    for (i = 0; i < 8; i++) {
        v |= (uint64_t)p[i] << (i * 8);
    }
    return v;
}

static int extract_ip16_port(const struct sockaddr_storage *sa, socklen_t n, uint8_t ip16[16], uint16_t *port,
                             uint8_t *af_out);

static uint64_t hash_player_ip(uint64_t salt, const struct sockaddr_storage *sa, socklen_t n)
{
    uint8_t ip16[16];
    uint64_t lo;
    uint64_t hi;
    uint64_t h;
    if (extract_ip16_port(sa, n, ip16, NULL, NULL) != 0) {
        return 0;
    }
    lo = read_u64_le(ip16);
    hi = read_u64_le(ip16 + 8);
    h = splitmix64(salt ^ lo) ^ splitmix64((salt + 0x9E3779B97F4A7C15ull) ^ hi);
    return h ? h : 1ull;
}

static void stats_init(RelayStats *st, const char *path, uint64_t now)
{
    FILE *f;
    memset(st, 0, sizeof *st);
    st->path = (path && path[0]) ? path : NULL;
    st->start_ms = now;
    st->last_flush_ms = now;
    if (st->path) {
        f = fopen(st->path, "rb");
        if (f) {
            StatsDisk tmp;
            size_t got = fread(&tmp, 1, sizeof tmp, f);
            fclose(f);
            if (got == sizeof tmp && tmp.magic == STATS_MAGIC && tmp.version == STATS_VERSION && tmp.ip_salt != 0) {
                st->disk = tmp;
                return;
            }
            if (!g_quiet) {
                fprintf(stderr, "sf33-relay: ignoring incompatible stats file %s\n", st->path);
            }
        }
    }
    st->disk.magic = STATS_MAGIC;
    st->disk.version = STATS_VERSION;
    st->disk.ip_salt = ((uint64_t)rng_nonzero_u32() << 32) | (uint64_t)rng_nonzero_u32();
    st->disk.since_unix = (int64_t)time(NULL);
    st->dirty = st->path ? 1 : 0;
}

static void stats_save(RelayStats *st, uint64_t now)
{
    char tmp_path[4200];
    FILE *f;
    int wrote_ok;
    if (!st || !st->path) {
        return;
    }
    if (snprintf(tmp_path, sizeof tmp_path, "%s.tmp", st->path) >= (int)sizeof tmp_path) {
        return;
    }
    f = fopen(tmp_path, "wb");
    if (!f) {
        if (!g_quiet) {
            fprintf(stderr, "sf33-relay: cannot write stats temp file %s\n", tmp_path);
        }
        return;
    }
    wrote_ok = fwrite(&st->disk, 1, sizeof st->disk, f) == sizeof st->disk;
    if (fflush(f) != 0) {
        wrote_ok = 0;
    }
    if (fclose(f) != 0) {
        wrote_ok = 0;
    }
    if (!wrote_ok) {
        (void)remove(tmp_path);
        return;
    }
#ifdef _WIN32
    (void)remove(st->path);
#endif
    if (rename(tmp_path, st->path) != 0) {
        (void)remove(tmp_path);
        return;
    }
    st->dirty = 0;
    st->last_flush_ms = now;
}

static void stats_record_player(RelayStats *st, const struct sockaddr_storage *sa, socklen_t n, uint32_t add_flags)
{
    uint64_t h;
    int64_t now_u;
    int free_ix = -1;
    int oldest_ix = 0;
    int i;
    if (!st) {
        return;
    }
    h = hash_player_ip(st->disk.ip_salt, sa, n);
    if (h == 0) {
        return;
    }
    now_u = (int64_t)time(NULL);
    for (i = 0; i < STATS_PLAYER_SLOTS; i++) {
        PlayerSeen *p = &st->disk.players[i];
        if (p->hash == 0) {
            if (free_ix < 0) {
                free_ix = i;
            }
            continue;
        }
        if (p->hash == h) {
            uint32_t added = add_flags & ~p->flags;
            if ((added & STATS_FLAG_MATCHED) != 0) {
                st->disk.total_unique_match_players++;
            }
            if (added != 0 || now_u - p->last_seen_unix >= 3600) {
                st->dirty = 1;
            }
            p->flags |= add_flags;
            p->last_seen_unix = now_u;
            return;
        }
        if (p->last_seen_unix < st->disk.players[oldest_ix].last_seen_unix) {
            oldest_ix = i;
        }
    }
    i = (free_ix >= 0) ? free_ix : oldest_ix;
    st->disk.players[i].hash = h;
    st->disk.players[i].last_seen_unix = now_u;
    st->disk.players[i].flags = add_flags;
    st->disk.players[i].pad = 0;
    st->disk.total_unique_online++;
    if ((add_flags & STATS_FLAG_MATCHED) != 0) {
        st->disk.total_unique_match_players++;
    }
    st->dirty = 1;
}

typedef struct StatsSnapshot {
    uint64_t uptime_sec;
    uint64_t active_waiting;
    uint64_t active_paired;
    uint64_t unique_online_24h;
    uint64_t unique_online_7d;
    uint64_t unique_match_24h;
    uint64_t p2p_matches;
} StatsSnapshot;

static void stats_snapshot(const RelayStats *st, const Room *rooms, int max_rooms, uint64_t now, StatsSnapshot *out)
{
    int64_t now_u = (int64_t)time(NULL);
    int i;
    memset(out, 0, sizeof *out);
    out->uptime_sec = (now >= st->start_ms) ? (now - st->start_ms) / 1000ull : 0ull;
    for (i = 0; i < max_rooms; i++) {
        if (rooms[i].state == ROOM_WAITING) {
            out->active_waiting++;
        } else if (rooms[i].state == ROOM_PAIRED) {
            out->active_paired++;
        }
    }
    for (i = 0; i < STATS_PLAYER_SLOTS; i++) {
        const PlayerSeen *p = &st->disk.players[i];
        int64_t age;
        if (p->hash == 0) {
            continue;
        }
        age = now_u - p->last_seen_unix;
        if (age < 0) {
            age = 0;
        }
        if (age <= 86400) {
            out->unique_online_24h++;
            if ((p->flags & STATS_FLAG_MATCHED) != 0) {
                out->unique_match_24h++;
            }
        }
        if (age <= 604800) {
            out->unique_online_7d++;
        }
    }
    if (st->disk.total_matches_paired >= st->disk.total_relayed_matches) {
        out->p2p_matches = st->disk.total_matches_paired - st->disk.total_relayed_matches;
    }
}

static int format_stats_json(const RelayStats *st, const Room *rooms, int max_rooms, uint64_t now, char *out,
                             size_t cap)
{
    StatsSnapshot sn;
    char b[14][24];
    stats_snapshot(st, rooms, max_rooms, now, &sn);
    return snprintf(out, cap,
                    "{\n"
                    "  \"server_version\": \"%s\",\n"
                    "  \"uptime_sec\": %s,\n"
                    "  \"active_waiting_rooms\": %s,\n"
                    "  \"active_paired_matches\": %s,\n"
                    "  \"unique_online_players\": %s,\n"
                    "  \"unique_online_24h\": %s,\n"
                    "  \"unique_online_7d\": %s,\n"
                    "  \"unique_match_players\": %s,\n"
                    "  \"unique_match_24h\": %s,\n"
                    "  \"total_rooms_opened\": %s,\n"
                    "  \"total_matches_paired\": %s,\n"
                    "  \"total_p2p_matches\": %s,\n"
                    "  \"total_relayed_matches\": %s,\n"
                    "  \"last_match_unix\": %s,\n"
                    "  \"since_unix\": %s\n"
                    "}\n",
                    SERVER_VERSION,
                    fmt_u64(sn.uptime_sec, b[0]),
                    fmt_u64(sn.active_waiting, b[1]),
                    fmt_u64(sn.active_paired, b[2]),
                    fmt_u64(st->disk.total_unique_online, b[3]),
                    fmt_u64(sn.unique_online_24h, b[4]),
                    fmt_u64(sn.unique_online_7d, b[5]),
                    fmt_u64(st->disk.total_unique_match_players, b[6]),
                    fmt_u64(sn.unique_match_24h, b[7]),
                    fmt_u64(st->disk.total_rooms_opened, b[8]),
                    fmt_u64(st->disk.total_matches_paired, b[9]),
                    fmt_u64(sn.p2p_matches, b[10]),
                    fmt_u64(st->disk.total_relayed_matches, b[11]),
                    fmt_u64(st->disk.last_match_unix > 0 ? (uint64_t)st->disk.last_match_unix : 0ull, b[12]),
                    fmt_u64(st->disk.since_unix > 0 ? (uint64_t)st->disk.since_unix : 0ull, b[13]));
}

static int format_stats_html(const RelayStats *st, const Room *rooms, int max_rooms, uint64_t now, char *out,
                             size_t cap)
{
    StatsSnapshot sn;
    char b[11][24];
    char up[32];
    stats_snapshot(st, rooms, max_rooms, now, &sn);
    fmt_uptime(sn.uptime_sec, up);
    return snprintf(out, cap,
                    "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
                    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                    "<meta http-equiv=\"refresh\" content=\"15\">"
                    "<title>SF33RDSXB Relay Stats</title>"
                    "<style>"
                    "body{margin:0;padding:24px;background:#0f141d;color:#e8eef7;font-family:system-ui,sans-serif}"
                    ".wrap{max-width:720px;margin:0 auto}"
                    "h1{margin:0 0 6px;font-size:22px}.sub{color:#8fa3bf;font-size:13px;margin:0 0 20px}"
                    ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:12px}"
                    ".card{background:#182130;border:1px solid #28364d;border-radius:10px;padding:14px}"
                    ".lbl{color:#8fa3bf;font-size:12px;margin-bottom:6px}"
                    ".val{font-size:26px;font-weight:700;font-variant-numeric:tabular-nums}"
                    ".foot{margin-top:20px;color:#8fa3bf;font-size:12px}a{color:#7cc4ff}"
                    "</style></head><body><div class=\"wrap\">"
                    "<h1>SF33RDSXB Relay</h1>"
                    "<p class=\"sub\">Version %s &middot; Uptime %s &middot; Auto-refresh 15s</p>"
                    "<div class=\"grid\">"
                    "<div class=\"card\"><div class=\"lbl\">Waiting Rooms</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Active Matches</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Match Players (All)</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Online Visitors (All)</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Active Players (24h)</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Online Visitors (7d)</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Matches Played</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Direct P2P</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Relayed</div><div class=\"val\">%s</div></div>"
                    "<div class=\"card\"><div class=\"lbl\">Rooms Opened</div><div class=\"val\">%s</div></div>"
                    "</div><p class=\"foot\">Raw JSON: <a href=\"/stats.json\">/stats.json</a> &middot; "
                    "Health: <a href=\"/healthz\">/healthz</a> &middot; No raw IP addresses are stored.</p>"
                    "</div></body></html>\n",
                    SERVER_VERSION, up,
                    fmt_u64(sn.active_waiting, b[0]),
                    fmt_u64(sn.active_paired, b[1]),
                    fmt_u64(st->disk.total_unique_match_players, b[2]),
                    fmt_u64(st->disk.total_unique_online, b[3]),
                    fmt_u64(sn.unique_online_24h, b[4]),
                    fmt_u64(sn.unique_online_7d, b[5]),
                    fmt_u64(st->disk.total_matches_paired, b[6]),
                    fmt_u64(sn.p2p_matches, b[7]),
                    fmt_u64(st->disk.total_relayed_matches, b[8]),
                    fmt_u64(st->disk.total_rooms_opened, b[9]));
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
    set_nonblock(s);
    return s;
}

static sock_t open_http_socket(const char *bind_ip, int port)
{
    sock_t s = SOCK_NONE;
    int reuse = 1;
    int want_v6 = 1;
    int have_v4_addr = 0;
    int have_v6_addr = 0;
    struct in_addr addr4;
    struct in6_addr addr6;
    if (port <= 0) {
        return SOCK_NONE;
    }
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
            return SOCK_NONE;
        }
    } else {
        addr6 = in6addr_any;
        have_v6_addr = 1;
    }

    if (want_v6 && have_v6_addr) {
        struct sockaddr_in6 a6;
        int off = 0;
        s = socket(AF_INET6, SOCK_STREAM, 0);
        if (s != SOCK_NONE) {
            (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof reuse);
            if (!bind_ip || !bind_ip[0] || strcmp(bind_ip, "::") == 0) {
                (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof off);
            }
            memset(&a6, 0, sizeof a6);
            a6.sin6_family = AF_INET6;
            a6.sin6_addr = addr6;
            a6.sin6_port = htons((uint16_t)port);
            if (bind(s, (struct sockaddr *)&a6, sizeof a6) != 0 || listen(s, 16) != 0) {
                sock_close(s);
                s = SOCK_NONE;
            }
        }
    }

    if (s == SOCK_NONE && (have_v4_addr || !bind_ip || !bind_ip[0])) {
        struct sockaddr_in a4;
        s = socket(AF_INET, SOCK_STREAM, 0);
        if (s == SOCK_NONE) {
            return SOCK_NONE;
        }
        (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof reuse);
        memset(&a4, 0, sizeof a4);
        a4.sin_family = AF_INET;
        a4.sin_addr.s_addr = have_v4_addr ? addr4.s_addr : htonl(INADDR_ANY);
        a4.sin_port = htons((uint16_t)port);
        if (bind(s, (struct sockaddr *)&a4, sizeof a4) != 0 || listen(s, 16) != 0) {
            sock_close(s);
            return SOCK_NONE;
        }
    }

    if (s != SOCK_NONE) {
        set_nonblock(s);
    }
    return s;
}

static void send_http_response(sock_t fd, const char *status, const char *ctype, const char *body, int body_len)
{
    char resp[4096];
    int hdr_len;
    if (body_len < 0) {
        body_len = 0;
    }
    hdr_len = snprintf(resp, sizeof resp,
                       "HTTP/1.1 %s\r\n"
                       "Content-Type: %s\r\n"
                       "Content-Length: %d\r\n"
                       "Cache-Control: no-store\r\n"
                       "Access-Control-Allow-Origin: *\r\n"
                       "Connection: close\r\n\r\n",
                       status, ctype, body_len);
    if (hdr_len > 0 && (size_t)(hdr_len + body_len) < sizeof resp) {
        memcpy(resp + hdr_len, body, (size_t)body_len);
        (void)send(fd, resp, hdr_len + body_len, 0);
    } else if (hdr_len > 0) {
        (void)send(fd, resp, hdr_len, 0);
        if (body_len > 0) {
            (void)send(fd, body, body_len, 0);
        }
    }
}

static void handle_http_request(HttpClient *c, const RelayStats *st, const Room *rooms, int max_rooms, uint64_t now)
{
    char body[3584];
    int n;
    if (strncmp(c->req, "GET /stats.json ", 16) == 0 || strncmp(c->req, "GET /stats.json?", 16) == 0) {
        n = format_stats_json(st, rooms, max_rooms, now, body, sizeof body);
        if (n > 0 && (size_t)n < sizeof body) {
            send_http_response(c->fd, "200 OK", "application/json; charset=utf-8", body, n);
        } else {
            send_http_response(c->fd, "500 Internal Server Error", "text/plain", "error\n", 6);
        }
    } else if (strncmp(c->req, "GET /healthz ", 13) == 0) {
        send_http_response(c->fd, "200 OK", "text/plain; charset=utf-8", "ok\n", 3);
    } else if (strncmp(c->req, "GET / ", 6) == 0 || strncmp(c->req, "GET /?", 6) == 0) {
        n = format_stats_html(st, rooms, max_rooms, now, body, sizeof body);
        if (n > 0 && (size_t)n < sizeof body) {
            send_http_response(c->fd, "200 OK", "text/html; charset=utf-8", body, n);
        } else {
            send_http_response(c->fd, "500 Internal Server Error", "text/plain", "error\n", 6);
        }
    } else {
        send_http_response(c->fd, "404 Not Found", "text/plain; charset=utf-8", "not found\n", 10);
    }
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
                          RelayStats *stats, const uint8_t *buf, int len, const struct sockaddr_storage *from,
                          socklen_t from_n, uint64_t now)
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
        rooms[free_ix].relayed_counted = 0;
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
        stats->disk.total_rooms_opened++;
        stats->dirty = 1;
        stats_record_player(stats, from, from_n, STATS_FLAG_ONLINE | STATS_FLAG_HOSTED);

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
            rooms[idx].relayed_counted = 0;
            rooms[idx].guest_token = rng_nonzero_u32();
            rooms[idx].guest_nonce = pkt.u.join_req.client_nonce;
            memcpy(&rooms[idx].guest_addr, from, (size_t)from_n);
            rooms[idx].guest_addr_n = from_n;
            rooms[idx].matched_ms = now;
            rooms[idx].last_active_ms = now;
            stats->disk.total_matches_paired++;
            stats->disk.last_match_unix = (int64_t)time(NULL);
            stats->dirty = 1;
            stats_record_player(stats, &rooms[idx].host_addr, rooms[idx].host_addr_n,
                                STATS_FLAG_ONLINE | STATS_FLAG_HOSTED | STATS_FLAG_MATCHED);
            stats_record_player(stats, from, from_n, STATS_FLAG_ONLINE | STATS_FLAG_MATCHED);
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
        stats_record_player(stats, from, from_n, STATS_FLAG_ONLINE);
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
            if (!rooms[idx].relayed_counted) {
                rooms[idx].relayed_counted = 1;
                stats->disk.total_relayed_matches++;
                stats->dirty = 1;
            }
            stats->disk.total_relayed_packets++;
            (void)sendto(s, (const char *)buf, len, 0, (const struct sockaddr *)&rooms[idx].guest_addr,
                         rooms[idx].guest_addr_n);
        } else if (pkt.u.data.token == rooms[idx].guest_token && rooms[idx].guest_token != 0) {
            memcpy(&rooms[idx].guest_addr, from, (size_t)from_n);
            rooms[idx].guest_addr_n = from_n;
            rooms[idx].last_active_ms = now;
            if (!rooms[idx].relayed_counted) {
                rooms[idx].relayed_counted = 1;
                stats->disk.total_relayed_matches++;
                stats->dirty = 1;
            }
            stats->disk.total_relayed_packets++;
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
           "  -s, --stats-file <path> Persist anonymous player/match stats (or SF33_RELAY_STATS_FILE)\n"
           "  -H, --http-port <port>  TCP port for stats dashboard/JSON (default off or SF33_RELAY_HTTP_PORT)\n"
           "  -q, --quiet             Suppress room lifecycle logs\n"
           "  -v, --version           Print version and exit\n"
           "  -h, --help              Show this help text\n",
           prog, SF_RELAY_PORT, MAX_ROOMS_CAP, DEFAULT_MAX_ROOMS);
}

int main(int argc, char **argv)
{
    int port = SF_RELAY_PORT;
    int http_port = 0;
    const char *bind_ip = NULL;
    const char *stats_file = NULL;
    int max_rooms = DEFAULT_MAX_ROOMS;
    const char *env;
    sock_t s;
    sock_t hs = SOCK_NONE;
    Room *rooms;
    IpRateSlot *rl_slots;
    RelayStats stats;
    HttpClient http_clients[HTTP_MAX_CLIENTS];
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
    if ((env = getenv("SF33_RELAY_STATS_FILE")) != NULL && env[0]) {
        stats_file = env;
    }
    if ((env = getenv("SF33_RELAY_HTTP_PORT")) != NULL && env[0]) {
        http_port = atoi(env);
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
        if ((strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--stats-file") == 0) && i + 1 < argc) {
            stats_file = argv[++i];
            continue;
        }
        if ((strcmp(argv[i], "-H") == 0 || strcmp(argv[i], "--http-port") == 0) && i + 1 < argc) {
            http_port = atoi(argv[++i]);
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
    if (http_port < 0 || http_port > 65535) {
        fprintf(stderr, "sf33-relay: invalid http-port %d\n", http_port);
        return 1;
    }
    if (max_rooms < 1 || max_rooms > MAX_ROOMS_CAP) {
        fprintf(stderr, "sf33-relay: max-rooms must be between 1 and %d\n", MAX_ROOMS_CAP);
        return 1;
    }

#ifndef _WIN32
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);
#endif

    rng_seed();
    s = open_server_socket(bind_ip, port);
    if (s == SOCK_NONE) {
        fprintf(stderr, "sf33-relay: could not bind UDP port %d\n", port);
        return 1;
    }
    if (http_port > 0) {
        hs = open_http_socket(bind_ip, http_port);
        if (hs == SOCK_NONE) {
            fprintf(stderr, "sf33-relay: could not bind TCP HTTP port %d\n", http_port);
            sock_close(s);
            return 1;
        }
    }

    rooms = calloc((size_t)max_rooms, sizeof *rooms);
    rl_slots = calloc(RL_SLOTS, sizeof *rl_slots);
    if (!rooms || !rl_slots) {
        fprintf(stderr, "sf33-relay: out of memory\n");
        free(rooms);
        free(rl_slots);
        if (hs != SOCK_NONE) {
            sock_close(hs);
        }
        sock_close(s);
        return 1;
    }

    for (i = 0; i < HTTP_MAX_CLIENTS; i++) {
        http_clients[i].fd = SOCK_NONE;
        http_clients[i].open_ms = 0;
        http_clients[i].req_n = 0;
    }
    stats_init(&stats, stats_file, now_ms());

    if (!g_quiet) {
        fprintf(stdout, "sf33-relay %s listening on UDP %s:%d (max %d rooms)\n",
                SERVER_VERSION, bind_ip && bind_ip[0] ? bind_ip : "[::]", port, max_rooms);
        if (hs != SOCK_NONE) {
            fprintf(stdout, "sf33-relay HTTP stats listening on TCP %s:%d\n",
                    bind_ip && bind_ip[0] ? bind_ip : "[::]", http_port);
        }
        fflush(stdout);
    }

    while (g_running) {
        fd_set rfds;
        struct timeval tv;
        uint64_t now;
        int rc;
#ifndef _WIN32
        int max_fd = (int)s;
#endif

        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        if (hs != SOCK_NONE) {
            FD_SET(hs, &rfds);
#ifndef _WIN32
            if ((int)hs > max_fd) {
                max_fd = (int)hs;
            }
#endif
        }
        for (i = 0; i < HTTP_MAX_CLIENTS; i++) {
            if (http_clients[i].fd != SOCK_NONE) {
                FD_SET(http_clients[i].fd, &rfds);
#ifndef _WIN32
                if ((int)http_clients[i].fd > max_fd) {
                    max_fd = (int)http_clients[i].fd;
                }
#endif
            }
        }
        tv.tv_sec = 0;
        tv.tv_usec = 250000;
#ifdef _WIN32
        rc = select(0, &rfds, NULL, NULL, &tv);
#else
        rc = select(max_fd + 1, &rfds, NULL, NULL, &tv);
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
                handle_packet(s, rooms, max_rooms, rl_slots, &stats, buf, n, &from, from_n, now);
            }
        }
        if (rc > 0 && hs != SOCK_NONE && FD_ISSET(hs, &rfds)) {
            for (;;) {
                struct sockaddr_storage from;
                socklen_t from_n = sizeof from;
                sock_t cfd = accept(hs, (struct sockaddr *)&from, &from_n);
                int slot = -1;
                if (cfd == SOCK_NONE) {
                    break;
                }
                set_nonblock(cfd);
                for (i = 0; i < HTTP_MAX_CLIENTS; i++) {
                    if (http_clients[i].fd == SOCK_NONE) {
                        slot = i;
                        break;
                    }
                }
                if (slot < 0) {
                    sock_close(cfd);
                } else {
                    http_clients[slot].fd = cfd;
                    http_clients[slot].open_ms = now;
                    http_clients[slot].req_n = 0;
                    http_clients[slot].req[0] = '\0';
                }
            }
        }
        for (i = 0; i < HTTP_MAX_CLIENTS; i++) {
            HttpClient *c = &http_clients[i];
            if (c->fd == SOCK_NONE) {
                continue;
            }
            if (rc > 0 && FD_ISSET(c->fd, &rfds)) {
                int space = (int)sizeof(c->req) - 1 - c->req_n;
                if (space > 0) {
                    int n = (int)recv(c->fd, c->req + c->req_n, space, 0);
                    if (n > 0) {
                        c->req_n += n;
                        c->req[c->req_n] = '\0';
                    } else if (n == 0) {
                        sock_close(c->fd);
                        c->fd = SOCK_NONE;
                        continue;
                    }
                }
                if (strstr(c->req, "\r\n\r\n") != NULL || strstr(c->req, "\n\n") != NULL ||
                    c->req_n >= (int)sizeof(c->req) - 1) {
                    handle_http_request(c, &stats, rooms, max_rooms, now);
                    sock_close(c->fd);
                    c->fd = SOCK_NONE;
                    continue;
                }
            }
            if (now - c->open_ms > HTTP_IDLE_MS) {
                sock_close(c->fd);
                c->fd = SOCK_NONE;
            }
        }
        expire_rooms(rooms, max_rooms, now);
        if (stats.dirty && stats.path && now - stats.last_flush_ms >= STATS_FLUSH_MS) {
            stats_save(&stats, now);
        }
    }

    if (stats.path && stats.dirty) {
        stats_save(&stats, now_ms());
    }
    for (i = 0; i < HTTP_MAX_CLIENTS; i++) {
        if (http_clients[i].fd != SOCK_NONE) {
            sock_close(http_clients[i].fd);
        }
    }
    if (hs != SOCK_NONE) {
        sock_close(hs);
    }
    free(rooms);
    free(rl_slots);
    sock_close(s);
    return 0;
}
