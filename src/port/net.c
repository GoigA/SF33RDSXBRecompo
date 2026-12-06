/* Netplay: two machines play one versus game over UDP, by direct IP, with
 * rollback.
 *
 * Both run the same game: the port computes the same frames on every
 * build and processor (the sync hash, src/port/sync.c), so two machines
 * that start from the same state and read the same pads each frame stay
 * the same. A session starts both from the state start-up left
 * (src/port/state.c), with the host's game settings, and walks the menus
 * to the versus character select on its own; from there each frame's
 * pads are the host's on port 0 (player 1) and the guest's on port 1.
 *
 * A frame does not wait for the other machine's pad: it runs on a guess
 * (the pad that machine held last), and when the real pad comes and
 * differs, the game goes back to that frame (src/port/history.c) and
 * runs the frames since again, unseen and unheard, before the next shown
 * one. Each machine's own pad is used a few frames late (the input
 * delay), which leaves the other's that long to arrive.
 *
 * Every packet carries this machine's pads not yet acknowledged, the
 * last frame of the other's it has, the frame it is on (the one ahead
 * waits a frame now and then to keep the two together), and now and then
 * the sync hash of a frame both have settled: two that differ end the
 * game (a desync).
 *
 * A machine on the same network is found by the lobby (src/port/lobby.c),
 * apart from these packets. Joining it sends PK_HELLO to the address the
 * announcement names (the host's own address, not whichever interface the
 * broadcast left by).
 *
 * SF_NET_HOST=PORT or SF_NET_JOIN=ADDRESS[:PORT] start a session at
 * start-up, for tests. SF_NET_DELAY sets the input delay (frames);
 * SF_NET_LAG (ms) and SF_NET_LOSS (percent) hold back and drop this
 * machine's packets; SF_NET_FUZZ=SEED presses random pads;
 * SF_NET_FRAMES=N ends the program after frame N. */

#include "port/net_wire.h"
#include "port/pad.h"
#include "port/port.h"

#include "types.h"
#include "structs.h"

int sf_net_settings(struct _SAVE_W *sw, SystemDir *dir);

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#define WIN32_LEAN_AND_MEAN
#define NOGDI /* its Polygon is the game's name for another thing */
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define SOCK_NONE INVALID_SOCKET
#define sock_close closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define SOCK_NONE (-1)
#define sock_close close
#endif

#include <SDL3/SDL.h>

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING 256          /* frames of pads and hashes kept */
#define MAX_AHEAD 8       /* frames run past the other's last pad */
#define HASH_EVERY 30     /* frames between sync hashes */
#define TIMEOUT_MS 6000   /* no packet that long: the other has gone */
#define HELLO_BURST 8
#define HELLO_REFILL_MS 250

enum { ST_OFF, ST_HOSTING, ST_JOINING, ST_PLAYING };

extern struct _SAVE_W save_w[6];
extern SystemDir system_dir[6];

/* The menu walk from start-up to the versus character select: the same
 * presses on both machines (frames from the session's start). */
typedef struct Press {
    int frame;
    int port;
    uint16_t buttons;
    int analog; /* XB_A.. or -1 */
} Press;

static const Press k_walk[] = {
    { 300, 0, XB_START, -1 }, /* the Capcom logo */
    { 420, 0, XB_START, -1 }, /* the title: player 1 */
    { 440, 1, 0, XB_X }, /* player 2 joins (a pad joins on its first press) */
    { 560, 0, XB_DPAD_DOWN, -1 },
    { 600, 0, 0, XB_A }, /* VERSUS */
};
#define WALK_END 700

typedef struct Packet {
    uint8_t b[NET_PACKET_MAX];
    int n;
} Packet;

typedef struct Delayed {
    Packet p;
    Uint64 due;
} Delayed;

static struct {
    int state;
    int host; /* this machine is player 1 */
    sock_t s;
    int sock_family;
    int dual_stack;
    struct sockaddr_storage peer;
    socklen_t peer_n;
    int have_peer;
    uint32_t nonce;
    Uint64 last_heard;
    Uint64 last_hello;
    SfNetRateLimit hello_rl;

    /* the settings the session plays on (the host's) */
    struct _SAVE_W save;
    SystemDir dir;
    int japanese;
    int settings_on;
    uint8_t guest_pad[sizeof(_PAD_INFOR)];

    int delay;
    int cur; /* the last frame run */
    int resim;

    XbGamepad local[RING];
    int local_last; /* the last frame this machine's pad is set for */
    int local_acked;

    XbGamepad remote[RING];
    int remote_last; /* the other's pads are here up to this frame */
    XbGamepad guess[RING]; /* the guess each frame ran on */
    int guessed[RING];
    int mismatch; /* the first frame run on a wrong guess, or 0 */
    int remote_frame;

    uint32_t hash[RING];
    int hash_sent;
    int rhash_frame;
    uint32_t rhash;

    int stall_wait;
    Uint32 rtt_ms;
    Uint32 echo;

    /* tests */
    int lag_ms;
    int loss;
    uint32_t fuzz;
    int fuzz_on;
    int end_at;
    Delayed out[64];
    int out_n;
    char status[160];
    char calling[64];
    int heard_input; /* the guest's pads have come: it has begun */
    int banner;
    int menu_at; /* the frame the game came back to the mode menu, or 0 */
    int back_held;
} s_n;

/* ---- the wire ---- */

/* What both machines must have alike to play one game: this code, the
 * structures' sizes, the disc, and the retail image for the tables the
 * game reads past (src/port/retail.c). */
static uint32_t compat(void)
{
    uint64_t h = sf_afs_identity();
    h = (h ^ NET_VERSION) * 0x100000001B3ull;
    h = (h ^ sizeof(struct _SAVE_W)) * 0x100000001B3ull;
    h = (h ^ sizeof(SystemDir)) * 0x100000001B3ull;
    return (uint32_t)(h ^ (h >> 32));
}

static void raw_send_to(const Packet *p, const struct sockaddr_storage *to, socklen_t to_n)
{
    if (s_n.s == SOCK_NONE || !to || to_n <= 0 || p->n <= 0) {
        return;
    }
    (void)sendto(s_n.s, (const char *)p->b, p->n, 0, (const struct sockaddr *)to, to_n);
}

static void raw_send(const Packet *p)
{
    if (!s_n.have_peer) {
        return;
    }
    raw_send_to(p, &s_n.peer, s_n.peer_n);
}

static void send_packet(const Packet *p)
{
    if (s_n.loss > 0 && (int)(SDL_rand(100)) < s_n.loss) {
        return;
    }
    if (s_n.lag_ms > 0 && s_n.out_n < 64) {
        s_n.out[s_n.out_n].p = *p;
        s_n.out[s_n.out_n].due = SDL_GetTicks() + (Uint64)s_n.lag_ms;
        s_n.out_n++;
        return;
    }
    raw_send(p);
}

static void send_due(void)
{
    Uint64 now = SDL_GetTicks();
    int i = 0;
    while (i < s_n.out_n) {
        if (s_n.out[i].due <= now) {
            raw_send(&s_n.out[i].p);
            memmove(&s_n.out[i], &s_n.out[i + 1], (size_t)(s_n.out_n - i - 1) * sizeof s_n.out[0]);
            s_n.out_n--;
        } else {
            i++;
        }
    }
}

/* ---- the socket ---- */

static int wsa_init(void)
{
#ifdef _WIN32
    static int wsa;
    if (!wsa) {
        WSADATA w;
        if (WSAStartup(MAKEWORD(2, 2), &w) != 0) {
            return -1;
        }
        wsa = 1;
    }
#endif
    return 0;
}

static int sock_open_family(int family, int port, int allow_fallback)
{
    int off = 0;
#ifdef _WIN32
    u_long nb = 1;
#endif
    if (wsa_init() != 0) {
        return -1;
    }
    s_n.dual_stack = 0;
    s_n.sock_family = 0;
    if (family == AF_INET6) {
        struct sockaddr_in6 a6;
        s_n.s = socket(AF_INET6, SOCK_DGRAM, 0);
        if (s_n.s != SOCK_NONE) {
            /* Enable dual-stack so IPv4-mapped peers reach the same socket. */
            if (setsockopt(s_n.s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof off) == 0) {
                s_n.dual_stack = 1;
            }
            memset(&a6, 0, sizeof a6);
            a6.sin6_family = AF_INET6;
            a6.sin6_addr = in6addr_any;
            a6.sin6_port = htons((uint16_t)port);
            if (bind(s_n.s, (struct sockaddr *)&a6, sizeof a6) == 0) {
                s_n.sock_family = AF_INET6;
            } else {
                sock_close(s_n.s);
                s_n.s = SOCK_NONE;
                s_n.dual_stack = 0;
            }
        }
    }
    if (s_n.s == SOCK_NONE && (family == AF_INET || (family == AF_INET6 && allow_fallback))) {
        struct sockaddr_in a4;
        s_n.s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s_n.s == SOCK_NONE) {
            return -1;
        }
        memset(&a4, 0, sizeof a4);
        a4.sin_family = AF_INET;
        a4.sin_addr.s_addr = htonl(INADDR_ANY);
        a4.sin_port = htons((uint16_t)port);
        if (bind(s_n.s, (struct sockaddr *)&a4, sizeof a4) != 0) {
            sock_close(s_n.s);
            s_n.s = SOCK_NONE;
            return -1;
        }
        s_n.sock_family = AF_INET;
    }
    if (s_n.s == SOCK_NONE) {
        return -1;
    }
#ifdef _WIN32
    ioctlsocket(s_n.s, FIONBIO, &nb);
#else
    fcntl(s_n.s, F_SETFL, fcntl(s_n.s, F_GETFL, 0) | O_NONBLOCK);
#endif
    return 0;
}

static int sock_open(int port)
{
    return sock_open_family(AF_INET6, port, 1);
}

static int peer_set(const struct sockaddr *sa, socklen_t n)
{
    if (!sa || n <= 0 || (size_t)n > sizeof s_n.peer) {
        return -1;
    }
    memset(&s_n.peer, 0, sizeof s_n.peer);
    memcpy(&s_n.peer, sa, (size_t)n);
    s_n.peer_n = n;
    s_n.have_peer = 1;
    return 0;
}

static int is_v4mapped(const uint8_t ip[16])
{
    static const uint8_t k_prefix[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
    return memcmp(ip, k_prefix, 12) == 0;
}

static int norm_addr(const struct sockaddr_storage *sa, socklen_t n, uint8_t ip16[16], uint16_t *port, uint32_t *scope)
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
        *port = a4->sin_port;
        *scope = 0;
        return 0;
    }
    if (sa->ss_family == AF_INET6 && n >= (socklen_t)sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *a6 = (const struct sockaddr_in6 *)sa;
        memcpy(ip16, &a6->sin6_addr, 16);
        *port = a6->sin6_port;
        *scope = is_v4mapped(ip16) ? 0u : (uint32_t)a6->sin6_scope_id;
        return 0;
    }
    return -1;
}

static int addr_equal(const struct sockaddr_storage *a, socklen_t a_n, const struct sockaddr_storage *b, socklen_t b_n)
{
    uint8_t ip_a[16];
    uint8_t ip_b[16];
    uint16_t port_a;
    uint16_t port_b;
    uint32_t scope_a;
    uint32_t scope_b;
    if (norm_addr(a, a_n, ip_a, &port_a, &scope_a) != 0 ||
        norm_addr(b, b_n, ip_b, &port_b, &scope_b) != 0) {
        return 0;
    }
    return port_a == port_b && scope_a == scope_b && memcmp(ip_a, ip_b, 16) == 0;
}

/* Resolve the peer address via AF_UNSPEC and open a socket of its family. */
static int resolve_and_open(const char *text, int default_port)
{
    char host[256];
    char serv[16];
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *p;
    int port = 0;

    if (sf_net_parse_addr(text, default_port, host, sizeof host, &port) != 0) {
        return -1;
    }
    if (wsa_init() != 0) {
        return -1;
    }
    snprintf(serv, sizeof serv, "%d", port);
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, serv, &hints, &res) != 0 || !res) {
        return -1;
    }
    for (p = res; p; p = p->ai_next) {
        if (p->ai_family != AF_INET && p->ai_family != AF_INET6) {
            continue;
        }
        if (sock_open_family(p->ai_family, 0, 0) == 0) {
            if (peer_set(p->ai_addr, (socklen_t)p->ai_addrlen) == 0) {
                freeaddrinfo(res);
                return 0;
            }
            sock_close(s_n.s);
            s_n.s = SOCK_NONE;
        }
    }
    freeaddrinfo(res);
    return -1;
}

/* ---- the session ---- */

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_n.status, sizeof s_n.status, fmt, ap);
    va_end(ap);
    fprintf(stderr, "net: %s\n", s_n.status);
}

/* The match port this machine is bound to (a host's announcement says it). */
static int bound_port(void)
{
    struct sockaddr_storage a;
    socklen_t n = sizeof a;
    if (s_n.s == SOCK_NONE || getsockname(s_n.s, (struct sockaddr *)&a, &n) != 0) {
        return SF_NET_PORT;
    }
    if (a.ss_family == AF_INET) {
        return ntohs(((struct sockaddr_in *)&a)->sin_port);
    }
    if (a.ss_family == AF_INET6) {
        return ntohs(((struct sockaddr_in6 *)&a)->sin6_port);
    }
    return SF_NET_PORT;
}

/* The game starts again from start-up, both machines alike. */
static void begin(void)
{
    int i;
    sf_lobby_close(); /* the match has a player; the announcement stops */
    sf_hist_stop();
    sf_state_boot_restore();
    sf_language_force(s_n.japanese);
    sf_port_frame = 0;
    s_n.cur = 0;
    s_n.local_last = 0;
    s_n.local_acked = 0;
    s_n.remote_last = 0;
    s_n.remote_frame = 0;
    s_n.mismatch = 0;
    s_n.hash_sent = 0;
    s_n.rhash_frame = 0;
    s_n.heard_input = 0;
    s_n.menu_at = 0;
    s_n.back_held = 0;
    for (i = 0; i < RING; i++) {
        sf_net_pad_neutral(&s_n.local[i]);
        sf_net_pad_neutral(&s_n.remote[i]);
        s_n.guessed[i] = 0;
    }
    /* the first frames' own pads, before the delay has any */
    for (i = 1; i <= s_n.delay; i++) {
        sf_net_pad_neutral(&s_n.local[i % RING]);
    }
    s_n.local_last = s_n.delay;
    s_n.settings_on = 1;
    s_n.state = ST_PLAYING;
    s_n.last_heard = SDL_GetTicks();
    sf_hist_start(0);
    say("playing (input delay %d)", s_n.delay);
}

static void send_bye(void)
{
    Packet p;
    SfNetPacket pkt;
    memset(&pkt, 0, sizeof pkt);
    pkt.type = PK_BYE;
    pkt.nonce = s_n.nonce;
    p.n = sf_net_wire_encode(&pkt, p.b, sizeof p.b);
    if (p.n > 0) {
        raw_send(&p);
    }
}

static void end(const char *why)
{
    if (s_n.state == ST_OFF) {
        return;
    }
    send_bye();
    say("%s", why);
    sf_hist_stop();
    s_n.state = ST_OFF;
    s_n.settings_on = 0;
    if (s_n.s != SOCK_NONE) {
        sock_close(s_n.s);
        s_n.s = SOCK_NONE;
    }
    s_n.have_peer = 0;
    /* this machine's own game again, from the title */
    sf_state_boot_restore();
    sf_language_force(sf_language_japanese());
    sf_port_frame = 0;
    s_n.banner = 300; /* said over the title for five seconds (sf_net_banner) */
    if (s_n.end_at) {
        exit(2);
    }
}

static void env_tests(void)
{
    const char *e;
    s_n.delay = (e = getenv("SF_NET_DELAY")) ? atoi(e) : 2;
    if (s_n.delay < 0 || s_n.delay > 8) {
        s_n.delay = 2;
    }
    s_n.lag_ms = (e = getenv("SF_NET_LAG")) ? atoi(e) : 0;
    s_n.loss = (e = getenv("SF_NET_LOSS")) ? atoi(e) : 0;
    s_n.fuzz_on = (e = getenv("SF_NET_FUZZ")) != NULL;
    s_n.fuzz = e ? (uint32_t)strtoul(e, NULL, 0) * 2654435761u + 1 : 0;
    s_n.end_at = (e = getenv("SF_NET_FRAMES")) ? atoi(e) : 0;
}

int sf_net_host(int port)
{
    memset(&s_n, 0, sizeof s_n);
    s_n.s = SOCK_NONE;
    sf_net_rate_limit_init(&s_n.hello_rl, HELLO_BURST, HELLO_REFILL_MS);
    env_tests();
    if (!sf_retail_image_ok()) {
        say("Import the disc again first.");
        return -1;
    }
    if (sock_open(port) != 0) {
        say("port %d could not be opened", port);
        return -1;
    }
    s_n.host = 1;
    s_n.state = ST_HOSTING;
    s_n.save = save_w[1];
    s_n.dir = system_dir[1];
    s_n.japanese = sf_language_japanese();
    say("waiting for a player on port %d", port);
    return 0;
}

/* Hosting with the page's input delay. */
int sf_net_host_delay(int port, int delay)
{
    if (sf_net_host(port) != 0) {
        return -1;
    }
    if (!getenv("SF_NET_DELAY")) {
        s_n.delay = delay;
    }
    return 0;
}

/* This machine's address on its network, as another machine there would
 * call it (the way out a packet would take; nothing is sent). */
void sf_net_local_address(char *out, size_t n)
{
    struct sockaddr_in to4;
    struct sockaddr_in me4;
    struct sockaddr_in6 to6;
    struct sockaddr_in6 me6;
    socklen_t me_n;
    sock_t s;
    snprintf(out, n, "?");
    if (wsa_init() != 0) {
        return;
    }
    s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s != SOCK_NONE) {
        memset(&to4, 0, sizeof to4);
        to4.sin_family = AF_INET;
        to4.sin_port = htons(53);
        to4.sin_addr.s_addr = htonl(0x08080808u);
        me_n = sizeof me4;
        if (connect(s, (struct sockaddr *)&to4, sizeof to4) == 0 &&
            getsockname(s, (struct sockaddr *)&me4, &me_n) == 0 &&
            inet_ntop(AF_INET, &me4.sin_addr, out, (socklen_t)n) != NULL) {
            sock_close(s);
            return;
        }
        sock_close(s);
    }
    s = socket(AF_INET6, SOCK_DGRAM, 0);
    if (s != SOCK_NONE) {
        memset(&to6, 0, sizeof to6);
        to6.sin6_family = AF_INET6;
        to6.sin6_port = htons(53);
        if (inet_pton(AF_INET6, "2001:4860:4860::8888", &to6.sin6_addr) == 1) {
            me_n = sizeof me6;
            if (connect(s, (struct sockaddr *)&to6, sizeof to6) == 0 &&
                getsockname(s, (struct sockaddr *)&me6, &me_n) == 0) {
                inet_ntop(AF_INET6, &me6.sin6_addr, out, (socklen_t)n);
            }
        }
        sock_close(s);
    }
}

int sf_net_join(const char *address)
{
    memset(&s_n, 0, sizeof s_n);
    s_n.s = SOCK_NONE;
    env_tests();
    if (!sf_retail_image_ok()) {
        say("Import the disc again first.");
        return -1;
    }
    if (resolve_and_open(address, SF_NET_PORT) != 0) {
        say("%s could not be found", address);
        if (s_n.s != SOCK_NONE) {
            sock_close(s_n.s);
        }
        s_n.s = SOCK_NONE;
        return -1;
    }
    s_n.host = 0;
    s_n.state = ST_JOINING;
    s_n.nonce = SDL_rand_bits();
    if (s_n.nonce == 0) {
        s_n.nonce = 1;
    }
    memcpy(s_n.guest_pad, &save_w[1].Pad_Infor[0], sizeof s_n.guest_pad);
    s_n.last_heard = SDL_GetTicks();
    snprintf(s_n.calling, sizeof s_n.calling, "%s", address);
    say("calling %s", address);
    return 0;
}

/* Before a game begins (waiting, or calling): no more. */
void sf_net_cancel(void)
{
    if (s_n.state == ST_HOSTING || s_n.state == ST_JOINING) {
        if (s_n.s != SOCK_NONE) {
            sock_close(s_n.s);
            s_n.s = SOCK_NONE;
        }
        s_n.have_peer = 0;
        s_n.state = ST_OFF;
    }
}

void sf_net_stop(void)
{
    if (s_n.state == ST_PLAYING) {
        end("The network game ended.");
    } else {
        sf_net_cancel();
    }
}

/* The program is closing: tell the other player, without going back to
 * the title. Sent a few times, as a lost goodbye leaves them waiting. */
void sf_net_quit(void)
{
    int i;
    if (s_n.state == ST_PLAYING) {
        for (i = 0; i < 3; i++) {
            send_bye();
        }
        if (s_n.s != SOCK_NONE) {
            sock_close(s_n.s);
            s_n.s = SOCK_NONE;
        }
        s_n.state = ST_OFF;
    }
    sf_lobby_close();
    sf_net_cancel();
}

/* ---- packets in ---- */

static void send_reject_to(const struct sockaddr_storage *to, socklen_t to_n, uint32_t nonce, uint8_t reason)
{
    Packet p;
    SfNetPacket pkt;
    memset(&pkt, 0, sizeof pkt);
    pkt.type = PK_REJECT;
    pkt.nonce = nonce;
    pkt.u.reject.reason = reason;
    p.n = sf_net_wire_encode(&pkt, p.b, sizeof p.b);
    if (p.n > 0) {
        raw_send_to(&p, to, to_n);
    }
}

static void on_input(const SfNetInput *in)
{
    uint8_t i;
    if (in->first <= (uint32_t)INT_MAX - SEND_MAX) {
        for (i = 0; i < in->count; i++) {
            int f = (int)(in->first + (uint32_t)i);
            if (f == s_n.remote_last + 1) {
                const XbGamepad *x = &in->pads[i];
                s_n.remote[f % RING] = *x;
                s_n.remote_last = f;
                if (f <= s_n.cur && f >= WALK_END && s_n.guessed[f % RING] &&
                    !sf_net_pad_same(x, &s_n.guess[f % RING]) &&
                    (s_n.mismatch == 0 || f < s_n.mismatch)) {
                    s_n.mismatch = f;
                }
            }
        }
    }
    if (in->ack <= (uint32_t)INT_MAX && (int)in->ack <= s_n.local_last && (int)in->ack > s_n.local_acked) {
        s_n.local_acked = (int)in->ack;
    }
    if (in->frame <= (uint32_t)INT_MAX && (int)in->frame > s_n.remote_frame) {
        s_n.remote_frame = (int)in->frame;
    }
    if (in->hash_frame <= (uint32_t)INT_MAX && (int)in->hash_frame > s_n.rhash_frame) {
        s_n.rhash_frame = (int)in->hash_frame;
        s_n.rhash = in->hash_val;
    }
    s_n.echo = in->ts;
    if (in->echo) {
        s_n.rtt_ms = (Uint32)SDL_GetTicks() - in->echo;
    }
}

static void on_packet(const uint8_t *b, int n, const struct sockaddr_storage *from, socklen_t from_n)
{
    SfNetWireSizes sizes;
    SfNetPacket pkt;
    int rc;

    if (n <= 0) {
        return;
    }
    sizes.hello_pad = sizeof s_n.guest_pad;
    sizes.welcome_save = sizeof s_n.save;
    sizes.welcome_dir = sizeof s_n.dir;

    rc = sf_net_wire_decode_sized(b, (size_t)n, &sizes, &pkt);
    if (rc == NET_WIRE_ERR_VERSION && pkt.type == PK_HELLO && s_n.state == ST_HOSTING) {
        if (sf_net_rate_limit_allow(&s_n.hello_rl, SDL_GetTicks())) {
            send_reject_to(from, from_n, pkt.nonce, REJ_VERSION);
        }
        return;
    }
    if (rc != NET_WIRE_OK) {
        return;
    }

    if (pkt.type == PK_HELLO) {
        uint32_t want;
        if (s_n.state != ST_HOSTING) {
            return;
        }
        if (!sf_net_rate_limit_allow(&s_n.hello_rl, SDL_GetTicks())) {
            return;
        }
        want = compat();
        if (pkt.u.hello.compat != want) {
            send_reject_to(from, from_n, pkt.nonce, REJ_DATA);
            return;
        }
        if (peer_set((const struct sockaddr *)from, from_n) != 0) {
            return;
        }
        s_n.nonce = pkt.nonce;
        memcpy(s_n.guest_pad, pkt.u.hello.guest_pad, sizeof s_n.guest_pad);
        memcpy(&s_n.save.Pad_Infor[1], s_n.guest_pad, sizeof s_n.guest_pad);
        say("a player joined");
        begin();
        s_n.last_hello = 0;
        return;
    }

    if (!s_n.have_peer || pkt.nonce != s_n.nonce || !addr_equal(&s_n.peer, s_n.peer_n, from, from_n)) {
        return; /* another session's, or a stranger's */
    }

    switch (pkt.type) {
    case PK_WELCOME:
        if (s_n.state == ST_JOINING) {
            s_n.last_heard = SDL_GetTicks();
            s_n.delay = (int)pkt.u.welcome.delay;
            s_n.japanese = (int)pkt.u.welcome.japanese;
            memcpy(&s_n.save, pkt.u.welcome.save_data, sizeof s_n.save);
            memcpy(&s_n.dir, pkt.u.welcome.dir_data, sizeof s_n.dir);
            say("joined");
            begin();
        }
        break;
    case PK_REJECT:
        if (s_n.state == ST_JOINING) {
            uint8_t why = pkt.u.reject.reason;
            s_n.last_heard = SDL_GetTicks();
            say("%s", why == REJ_VERSION ? "The other machine has another version."
                      : why == REJ_DATA  ? "The other machine has other game data."
                                         : "The other machine said no.");
            sf_net_cancel();
        }
        break;
    case PK_INPUT:
        if (s_n.state == ST_PLAYING) {
            s_n.last_heard = SDL_GetTicks();
            s_n.heard_input = 1;
            on_input(&pkt.u.input);
        }
        break;
    case PK_BYE:
        if (s_n.state == ST_PLAYING) {
            s_n.last_heard = SDL_GetTicks();
            end("The other player left the game.");
        }
        break;
    default:
        break;
    }
}

static void receive(void)
{
    uint8_t b[1500];
    for (;;) {
        struct sockaddr_storage from;
        socklen_t from_n = sizeof from;
        int n = (int)recvfrom(s_n.s, (char *)b, (int)sizeof b, 0, (struct sockaddr *)&from, &from_n);
        if (n <= 0) {
            break;
        }
        on_packet(b, n, &from, from_n);
        if (s_n.state == ST_OFF) {
            break;
        }
    }
}

/* ---- packets out ---- */

static void send_hello(void)
{
    Packet p;
    SfNetPacket pkt;
    memset(&pkt, 0, sizeof pkt);
    pkt.type = PK_HELLO;
    pkt.nonce = s_n.nonce;
    pkt.u.hello.compat = compat();
    pkt.u.hello.version = NET_VERSION;
    pkt.u.hello.flags = 0;
    pkt.u.hello.guest_pad = s_n.guest_pad;
    pkt.u.hello.guest_pad_len = sizeof s_n.guest_pad;
    p.n = sf_net_wire_encode(&pkt, p.b, sizeof p.b);
    if (p.n > 0) {
        send_packet(&p);
    }
}

static void send_welcome(void)
{
    Packet p;
    SfNetPacket pkt;
    memset(&pkt, 0, sizeof pkt);
    pkt.type = PK_WELCOME;
    pkt.nonce = s_n.nonce;
    pkt.u.welcome.delay = (uint8_t)s_n.delay;
    pkt.u.welcome.japanese = (uint8_t)(s_n.japanese != 0);
    pkt.u.welcome.save_data = (const uint8_t *)&s_n.save;
    pkt.u.welcome.save_len = sizeof s_n.save;
    pkt.u.welcome.dir_data = (const uint8_t *)&s_n.dir;
    pkt.u.welcome.dir_len = sizeof s_n.dir;
    p.n = sf_net_wire_encode(&pkt, p.b, sizeof p.b);
    if (p.n > 0) {
        send_packet(&p);
    }
}

static void send_input(void)
{
    Packet p;
    SfNetPacket pkt;
    int first = s_n.local_acked + 1;
    int count = s_n.local_last - s_n.local_acked;
    int settled = s_n.cur < s_n.remote_last ? s_n.cur : s_n.remote_last;
    int hf;
    int i;
    if (count > SEND_MAX) {
        first = s_n.local_last - SEND_MAX + 1;
        count = SEND_MAX;
    }
    if (count < 0) {
        count = 0;
    }
    memset(&pkt, 0, sizeof pkt);
    pkt.type = PK_INPUT;
    pkt.nonce = s_n.nonce;
    pkt.u.input.first = (uint32_t)first;
    pkt.u.input.count = (uint8_t)count;
    for (i = 0; i < count; i++) {
        pkt.u.input.pads[i] = s_n.local[(first + i) % RING];
    }
    hf = settled - settled % HASH_EVERY;
    if (hf < 0 || settled - hf >= RING / 2) {
        hf = 0;
    }
    pkt.u.input.ack = (uint32_t)s_n.remote_last;
    pkt.u.input.frame = (uint32_t)s_n.cur;
    pkt.u.input.hash_frame = (uint32_t)hf;
    pkt.u.input.hash_val = hf ? s_n.hash[hf % RING] : 0;
    pkt.u.input.ts = (uint32_t)SDL_GetTicks() | 1u;
    pkt.u.input.echo = s_n.echo;
    p.n = sf_net_wire_encode(&pkt, p.b, sizeof p.b);
    if (p.n > 0) {
        send_packet(&p);
    }
}

/* ---- the frames ---- */

static void fuzz_pad(XbGamepad *x)
{
    /* a held pattern that changes every few frames, like hands do */
    static XbGamepad held;
    static int left;
    if (left-- <= 0) {
        uint32_t r;
        s_n.fuzz = s_n.fuzz * 1664525u + 1013904223u;
        r = s_n.fuzz >> 8;
        sf_net_pad_neutral(&held);
        held.buttons = (uint16_t)(r & 0xF);
        if (r & 0x10) {
            held.analog[(r >> 5) % 6] = 0xFF;
        }
        left = 2 + (int)((r >> 9) % 12);
    }
    *x = held;
}

/* xb_PADRead's pads in a netplay game: the frame's two players, or the
 * menu walk's presses (src/port/input.c). */
int sf_net_pads(XbGamepad *x, int ports)
{
    int f = sf_port_frame;
    int me = s_n.host ? 0 : 1;
    int other = 1 - me;
    int i;
    if (s_n.state != ST_PLAYING) {
        return 0;
    }
    for (i = 0; i < ports; i++) {
        memset(&x[i], 0, sizeof x[i]);
    }
    if (f < WALK_END) {
        sf_net_pad_neutral(&x[0]);
        sf_net_pad_neutral(&x[1]);
        for (i = 0; i < (int)(sizeof k_walk / sizeof k_walk[0]); i++) {
            if (f >= k_walk[i].frame && f < k_walk[i].frame + 6) {
                x[k_walk[i].port].buttons |= k_walk[i].buttons;
                if (k_walk[i].analog >= 0) {
                    x[k_walk[i].port].analog[k_walk[i].analog] = 0xFF;
                }
            }
        }
        s_n.guessed[f % RING] = 0;
        return 1;
    }
    x[me] = s_n.local[f % RING];
    if (f <= s_n.remote_last) {
        x[other] = s_n.remote[f % RING];
        s_n.guessed[f % RING] = 0;
    } else {
        /* not here yet: the last the other machine held */
        x[other] = s_n.remote[s_n.remote_last % RING];
        s_n.guess[f % RING] = x[other];
        s_n.guessed[f % RING] = 1;
    }
    return 1;
}

int sf_net_active(void)
{
    return s_n.state == ST_PLAYING || s_n.settings_on;
}

int sf_net_waiting(void)
{
    return s_n.state == ST_HOSTING || s_n.state == ST_JOINING;
}

int sf_net_resim(void)
{
    return s_n.resim;
}

/* The mode menu is running (src/port/netpage.c, from the menu): in a
 * session past the walk, the match is over. */
void sf_net_at_menu(void)
{
    if (s_n.state == ST_PLAYING && sf_port_frame > WALK_END && !s_n.menu_at) {
        s_n.menu_at = sf_port_frame;
    }
}

/* What the last session ended on, for a few seconds after (menu_ext.c
 * draws it); NULL when there is nothing to say. */
const char *sf_net_banner(void)
{
    if (s_n.banner <= 0 || s_n.state != ST_OFF) {
        return NULL;
    }
    s_n.banner--;
    return s_n.status;
}

const char *sf_net_status(void)
{
    return s_n.status;
}

/* The host's settings for the session's start-up (src/port/save.c). */
int sf_net_settings(struct _SAVE_W *sw, SystemDir *dir)
{
    if (!s_n.settings_on) {
        return 0;
    }
    *sw = s_n.save;
    *dir = s_n.dir;
    return 1;
}

static void run_frame(void)
{
    sf_game_frame();
    s_n.cur = sf_port_frame;
    s_n.hash[s_n.cur % RING] = sf_sync_hash();
    sf_hist_save(s_n.cur);
}

/* One turn of the main loop in a session (src/port/frame.c). */
void sf_net_tick(void)
{
    Uint64 now;
    int next;
    if (s_n.state == ST_OFF) {
        return;
    }
    receive();
    send_due();
    now = SDL_GetTicks(); /* after what came in (which sets last_heard) */
    if (s_n.state == ST_JOINING) {
        if (now - s_n.last_hello >= 250) {
            send_hello();
            s_n.last_hello = now;
        }
        if (now - s_n.last_heard > 10000) {
            say("No answer from %s.", s_n.calling);
            sf_net_cancel();
            return;
        }
        sf_game_frame(); /* this machine's own game (the page) meanwhile */
        return;
    }
    if (s_n.state == ST_HOSTING) {
        sf_lobby_poll(1, bound_port()); /* other machines on this network can find it */
        sf_game_frame();
        return;
    }
    if (s_n.state != ST_PLAYING) {
        return;
    }
    if (s_n.host && !s_n.heard_input && now - s_n.last_hello >= 100) {
        send_welcome(); /* until the guest's pads come */
        s_n.last_hello = now;
    }
    if (now - s_n.last_heard > TIMEOUT_MS) {
        end("The connection to the other player was lost.");
        return;
    }

    /* the walk to the character select: the same presses on both
     * machines, so run at once and unseen (as frames run again are) */
    if (s_n.cur < WALK_END) {
        int f;
        s_n.resim = 1;
        while (s_n.cur < WALK_END) {
            run_frame();
        }
        s_n.resim = 0;
        for (f = s_n.local_last + 1; f <= s_n.cur + s_n.delay; f++) {
            sf_net_pad_neutral(&s_n.local[f % RING]);
        }
        if (s_n.local_last < s_n.cur + s_n.delay) {
            s_n.local_last = s_n.cur + s_n.delay;
        }
        /* neither machine's pads count before it: as good as had */
        if (s_n.remote_last < WALK_END) {
            s_n.remote_last = WALK_END;
        }
        if (s_n.local_acked < WALK_END) {
            s_n.local_acked = WALK_END;
        }
        send_input();
        return;
    }

    /* the other's real pads differ from a guess: back, and again */
    if (s_n.mismatch) {
        int target = s_n.mismatch - 1;
        int to = s_n.cur;
        s_n.mismatch = 0;
        if (s_n.menu_at > target) {
            s_n.menu_at = 0; /* that frame is run again: it may go otherwise */
        }
        if (sf_hist_load(target) != 0) {
            end("The game could not go back far enough (desync).");
            return;
        }
        sf_port_frame = target;
        s_n.resim = 1;
        while (sf_port_frame < to) {
            run_frame();
        }
        s_n.resim = 0;
    }

    /* a desync: a settled frame that hashes otherwise there */
    if (s_n.rhash_frame && s_n.rhash_frame <= s_n.cur && s_n.rhash_frame <= s_n.remote_last &&
        s_n.cur - s_n.rhash_frame < RING && s_n.hash[s_n.rhash_frame % RING] != s_n.rhash) {
        char why[160];
        snprintf(why, sizeof why, "The two games went apart at frame %d (desync).", s_n.rhash_frame);
        end(why);
        return;
    }

    /* the match is over: the game is back at the mode menu, on a frame
     * both machines have settled (so not on a guess) */
    if (s_n.menu_at && s_n.menu_at <= s_n.remote_last) {
        end("The network game is over.");
        return;
    }

    next = s_n.cur + 1;
    if (getenv("SF_NET_DEBUG")) {
        static Uint64 last;
        if (now - last >= 1000) {
            last = now;
            fprintf(stderr, "net: frame %d, theirs to %d, they are at %d, rtt %u ms, acked %d of %d\n", s_n.cur,
                    s_n.remote_last, s_n.remote_frame, s_n.rtt_ms, s_n.local_acked, s_n.local_last);
        }
    }
    /* too far past the other's pads, or ahead of the other machine: wait
     * a frame */
    if (next > s_n.remote_last + MAX_AHEAD ||
        (s_n.stall_wait <= 0 && next - (s_n.remote_frame + (int)(s_n.rtt_ms * 60 / 2000)) > 2)) {
        if (next <= s_n.remote_last + MAX_AHEAD) {
            s_n.stall_wait = 20; /* not again for a while */
        }
        send_input();
        sf_video_wait_frame();
        return;
    }
    if (s_n.stall_wait > 0) {
        s_n.stall_wait--;
    }

    /* this machine's pad, for a few frames on */
    if (s_n.local_last < next + s_n.delay) {
        XbGamepad x;
        if (s_n.fuzz_on && next >= WALK_END) {
            fuzz_pad(&x);
        } else {
            sf_input_local(&x);
        }
        /* BACK held two seconds: leave the game */
        s_n.back_held = (x.buttons & XB_BACK) ? s_n.back_held + 1 : 0;
        if (s_n.back_held >= 120 && !s_n.fuzz_on) {
            end("You left the network game.");
            return;
        }
        s_n.local_last = next + s_n.delay;
        s_n.local[s_n.local_last % RING] = x;
    }
    run_frame();
    send_input();
    if (s_n.end_at && s_n.cur >= s_n.end_at) {
        fprintf(stderr, "net: frame %d reached\n", s_n.cur);
        sf_net_quit();
        exit(0);
    }
}

/* SF_NET_HOST / SF_NET_JOIN: a session from start-up. */
void sf_net_env(void)
{
    const char *h = getenv("SF_NET_HOST");
    const char *j = getenv("SF_NET_JOIN");
    if (h) {
        sf_net_host(*h ? atoi(h) : SF_NET_PORT);
    } else if (j) {
        sf_net_join(j);
    }
}
