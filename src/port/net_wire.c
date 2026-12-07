#include "port/net_wire.h"

#include <string.h>

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void sf_net_pad_put(uint8_t *out, const XbGamepad *pad)
{
    float f[4] = { pad->lx, pad->ly, pad->rx, pad->ry };
    int i;
    out[0] = (uint8_t)(pad->connected != 0);
    out[1] = (uint8_t)pad->buttons;
    out[2] = (uint8_t)(pad->buttons >> 8);
    memcpy(out + 3, pad->analog, 8);
    for (i = 0; i < 4; i++) {
        uint32_t u;
        memcpy(&u, &f[i], 4);
        put32(out + 11 + i * 4, u);
    }
}

void sf_net_pad_get(XbGamepad *pad, const uint8_t *in)
{
    float *f[4] = { &pad->lx, &pad->ly, &pad->rx, &pad->ry };
    int i;
    memset(pad, 0, sizeof *pad);
    pad->connected = (in[0] != 0);
    pad->buttons = (uint16_t)(in[1] | ((uint16_t)in[2] << 8));
    memcpy(pad->analog, in + 3, 8);
    for (i = 0; i < 4; i++) {
        uint32_t u = get32(in + 11 + i * 4);
        memcpy(f[i], &u, 4);
    }
}

int sf_net_pad_same(const XbGamepad *a, const XbGamepad *b)
{
    uint8_t x[PAD_BYTES];
    uint8_t y[PAD_BYTES];
    sf_net_pad_put(x, a);
    sf_net_pad_put(y, b);
    return memcmp(x, y, sizeof x) == 0;
}

void sf_net_pad_neutral(XbGamepad *pad)
{
    memset(pad, 0, sizeof *pad);
    pad->connected = 1;
}

int sf_net_wire_encode(const SfNetPacket *pkt, uint8_t *out, size_t cap)
{
    size_t total;
    size_t pos;
    uint8_t i;

    if (!pkt || !out) {
        return NET_WIRE_ERR_ARG;
    }
    if (pkt->type < PK_HELLO || pkt->type > PK_BYE) {
        return NET_WIRE_ERR_TYPE;
    }
    if (cap < NET_HEADER_BYTES) {
        return NET_WIRE_ERR_SIZE;
    }

    put32(out, NET_MAGIC);
    out[4] = pkt->type;
    put32(out + 5, pkt->nonce);

    switch (pkt->type) {
    case PK_HELLO: {
        const SfNetHello *h = &pkt->u.hello;
        if (h->guest_pad_len > 0 && !h->guest_pad) {
            return NET_WIRE_ERR_ARG;
        }
        if (h->guest_pad_len > NET_PACKET_MAX - 15u) {
            return NET_WIRE_ERR_SIZE;
        }
        total = 15u + h->guest_pad_len;
        if (total > cap) {
            return NET_WIRE_ERR_SIZE;
        }
        put32(out + 9, h->compat);
        out[13] = h->version;
        out[14] = h->flags;
        if (h->guest_pad_len > 0) {
            memcpy(out + 15, h->guest_pad, h->guest_pad_len);
        }
        return (int)total;
    }
    case PK_WELCOME: {
        const SfNetWelcome *w = &pkt->u.welcome;
        if (w->delay > NET_DELAY_MAX || w->japanese > 1) {
            return NET_WIRE_ERR_VALUE;
        }
        if ((w->save_len > 0 && !w->save_data) || (w->dir_len > 0 && !w->dir_data)) {
            return NET_WIRE_ERR_ARG;
        }
        if (w->save_len > NET_PACKET_MAX - 11u || w->dir_len > NET_PACKET_MAX - 11u - w->save_len) {
            return NET_WIRE_ERR_SIZE;
        }
        total = 11u + w->save_len + w->dir_len;
        if (total > cap) {
            return NET_WIRE_ERR_SIZE;
        }
        out[9] = w->delay;
        out[10] = w->japanese;
        pos = 11u;
        if (w->save_len > 0) {
            memcpy(out + pos, w->save_data, w->save_len);
            pos += w->save_len;
        }
        if (w->dir_len > 0) {
            memcpy(out + pos, w->dir_data, w->dir_len);
        }
        return (int)total;
    }
    case PK_REJECT: {
        uint8_t reason = pkt->u.reject.reason;
        if (reason < REJ_VERSION || reason > REJ_BUSY) {
            return NET_WIRE_ERR_VALUE;
        }
        if (cap < 10u) {
            return NET_WIRE_ERR_SIZE;
        }
        out[9] = reason;
        return 10;
    }
    case PK_INPUT: {
        const SfNetInput *in = &pkt->u.input;
        if (in->count > SEND_MAX) {
            return NET_WIRE_ERR_COUNT;
        }
        total = 38u + (size_t)in->count * PAD_BYTES;
        if (total > NET_PACKET_MAX || total > cap) {
            return NET_WIRE_ERR_SIZE;
        }
        put32(out + 9, in->first);
        out[13] = in->count;
        pos = 14u;
        for (i = 0; i < in->count; i++) {
            sf_net_pad_put(out + pos, &in->pads[i]);
            pos += PAD_BYTES;
        }
        put32(out + pos, in->ack);
        put32(out + pos + 4, in->frame);
        put32(out + pos + 8, in->hash_frame);
        put32(out + pos + 12, in->hash_val);
        put32(out + pos + 16, in->ts);
        put32(out + pos + 20, in->echo);
        return (int)total;
    }
    case PK_BYE:
        return NET_HEADER_BYTES;
    default:
        return NET_WIRE_ERR_TYPE;
    }
}

int sf_net_wire_decode(const uint8_t *buf, size_t len, SfNetPacket *out)
{
    return sf_net_wire_decode_sized(buf, len, NULL, out);
}

int sf_net_wire_decode_sized(const uint8_t *buf, size_t len, const SfNetWireSizes *sizes, SfNetPacket *out)
{
    uint8_t type;

    if (!buf || !out) {
        return NET_WIRE_ERR_ARG;
    }
    memset(out, 0, sizeof *out);

    if (len < NET_HEADER_BYTES) {
        return NET_WIRE_ERR_TRUNCATED;
    }
    if (len > NET_PACKET_MAX) {
        return NET_WIRE_ERR_SIZE;
    }
    if (get32(buf) != NET_MAGIC) {
        return NET_WIRE_ERR_MAGIC;
    }

    type = buf[4];
    out->type = type;
    out->nonce = get32(buf + 5);

    switch (type) {
    case PK_HELLO: {
        if (len < 15u) {
            return NET_WIRE_ERR_TRUNCATED;
        }
        if (sizes && sizes->hello_pad > 0) {
            size_t expected;
            if (sizes->hello_pad > NET_PACKET_MAX - 15u) {
                return NET_WIRE_ERR_SIZE;
            }
            expected = 15u + sizes->hello_pad;
            if (len < expected) {
                return NET_WIRE_ERR_TRUNCATED;
            }
            if (len > expected) {
                return NET_WIRE_ERR_TRAILING;
            }
        }
        out->u.hello.compat = get32(buf + 9);
        out->u.hello.version = buf[13];
        out->u.hello.flags = buf[14];
        out->u.hello.guest_pad = (len > 15u) ? (buf + 15) : NULL;
        out->u.hello.guest_pad_len = len - 15u;
        if (out->u.hello.version != NET_VERSION) {
            return NET_WIRE_ERR_VERSION;
        }
        return NET_WIRE_OK;
    }
    case PK_WELCOME: {
        if (len < 11u) {
            return NET_WIRE_ERR_TRUNCATED;
        }
        if (sizes && (sizes->welcome_save > 0 || sizes->welcome_dir > 0)) {
            size_t expected;
            if (sizes->welcome_save > NET_PACKET_MAX - 11u ||
                sizes->welcome_dir > NET_PACKET_MAX - 11u - sizes->welcome_save) {
                return NET_WIRE_ERR_SIZE;
            }
            expected = 11u + sizes->welcome_save + sizes->welcome_dir;
            if (len < expected) {
                return NET_WIRE_ERR_TRUNCATED;
            }
            if (len > expected) {
                return NET_WIRE_ERR_TRAILING;
            }
            out->u.welcome.save_data = sizes->welcome_save > 0 ? (buf + 11) : NULL;
            out->u.welcome.save_len = sizes->welcome_save;
            out->u.welcome.dir_data = sizes->welcome_dir > 0 ? (buf + 11 + sizes->welcome_save) : NULL;
            out->u.welcome.dir_len = sizes->welcome_dir;
        } else {
            out->u.welcome.save_data = (len > 11u) ? (buf + 11) : NULL;
            out->u.welcome.save_len = len - 11u;
            out->u.welcome.dir_data = NULL;
            out->u.welcome.dir_len = 0;
        }
        out->u.welcome.delay = buf[9];
        out->u.welcome.japanese = buf[10];
        if (out->u.welcome.delay > NET_DELAY_MAX || out->u.welcome.japanese > 1) {
            return NET_WIRE_ERR_VALUE;
        }
        return NET_WIRE_OK;
    }
    case PK_REJECT: {
        uint8_t reason;
        if (len < 10u) {
            return NET_WIRE_ERR_TRUNCATED;
        }
        if (len > 10u) {
            return NET_WIRE_ERR_TRAILING;
        }
        reason = buf[9];
        if (reason < REJ_VERSION || reason > REJ_BUSY) {
            return NET_WIRE_ERR_VALUE;
        }
        out->u.reject.reason = reason;
        return NET_WIRE_OK;
    }
    case PK_INPUT: {
        uint8_t count;
        uint8_t i;
        size_t expected;
        size_t pos;
        if (len < 14u) {
            return NET_WIRE_ERR_TRUNCATED;
        }
        count = buf[13];
        if (count > SEND_MAX) {
            return NET_WIRE_ERR_COUNT;
        }
        expected = 38u + (size_t)count * PAD_BYTES;
        if (len < expected) {
            return NET_WIRE_ERR_TRUNCATED;
        }
        if (len > expected) {
            return NET_WIRE_ERR_TRAILING;
        }
        out->u.input.first = get32(buf + 9);
        out->u.input.count = count;
        pos = 14u;
        for (i = 0; i < count; i++) {
            sf_net_pad_get(&out->u.input.pads[i], buf + pos);
            pos += PAD_BYTES;
        }
        out->u.input.ack = get32(buf + pos);
        out->u.input.frame = get32(buf + pos + 4);
        out->u.input.hash_frame = get32(buf + pos + 8);
        out->u.input.hash_val = get32(buf + pos + 12);
        out->u.input.ts = get32(buf + pos + 16);
        out->u.input.echo = get32(buf + pos + 20);
        return NET_WIRE_OK;
    }
    case PK_BYE:
        if (len > NET_HEADER_BYTES) {
            return NET_WIRE_ERR_TRAILING;
        }
        return NET_WIRE_OK;
    default:
        return NET_WIRE_ERR_TYPE;
    }
}

static int parse_port(const char *s, size_t len, int *port_out)
{
    uint32_t val = 0;
    size_t i;
    if (!s || len == 0) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < '0' || c > '9') {
            return -1;
        }
        val = val * 10u + (uint32_t)(c - '0');
        if (val > 65535u) {
            return -1;
        }
    }
    if (val == 0) {
        return -1;
    }
    *port_out = (int)val;
    return 0;
}

static int valid_host_chars(const char *s, size_t len)
{
    size_t i;
    if (len == 0) {
        return 0;
    }
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 0x20 || c >= 0x7F || c == '[' || c == ']') {
            return 0;
        }
    }
    return 1;
}

int sf_net_parse_addr(const char *text, int default_port, char *host_out, size_t host_cap, int *port_out)
{
    size_t text_len;
    size_t host_len;
    const char *host_start;
    int port;

    if (!text || !host_out || host_cap == 0 || !port_out) {
        return -1;
    }
    if (default_port <= 0 || default_port > 65535) {
        return -1;
    }

    text_len = strlen(text);
    if (text_len == 0) {
        return -1;
    }

    if (text[0] == '[') {
        const char *rb = strchr(text + 1, ']');
        if (!rb) {
            return -1;
        }
        host_start = text + 1;
        host_len = (size_t)(rb - host_start);
        if (!valid_host_chars(host_start, host_len) || memchr(host_start, ':', host_len) == NULL) {
            return -1;
        }
        if (rb[1] == '\0') {
            port = default_port;
        } else if (rb[1] == ':') {
            if (parse_port(rb + 2, strlen(rb + 2), &port) != 0) {
                return -1;
            }
        } else {
            return -1;
        }
    } else {
        size_t colons = 0;
        const char *last_colon = NULL;
        size_t i;
        for (i = 0; i < text_len; i++) {
            unsigned char c = (unsigned char)text[i];
            if (c <= 0x20 || c >= 0x7F || c == '[' || c == ']') {
                return -1;
            }
            if (c == ':') {
                colons++;
                last_colon = text + i;
            }
        }
        host_start = text;
        if (colons == 0 || colons >= 2) {
            host_len = text_len;
            port = default_port;
        } else {
            host_len = (size_t)(last_colon - text);
            if (host_len == 0) {
                return -1;
            }
            if (parse_port(last_colon + 1, strlen(last_colon + 1), &port) != 0) {
                return -1;
            }
        }
    }

    if (host_len == 0 || host_len >= host_cap) {
        return -1;
    }
    memcpy(host_out, host_start, host_len);
    host_out[host_len] = '\0';
    *port_out = port;
    return 0;
}

void sf_net_rate_limit_init(SfNetRateLimit *rl, uint32_t capacity, uint64_t refill_ms)
{
    if (!rl) {
        return;
    }
    rl->last_ms = 0;
    rl->tokens = capacity;
    rl->capacity = capacity;
    rl->refill_ms = refill_ms;
    rl->initialized = 0;
}

int sf_net_rate_limit_allow(SfNetRateLimit *rl, uint64_t now_ms)
{
    if (!rl || rl->capacity == 0) {
        return 0;
    }
    if (!rl->initialized) {
        rl->initialized = 1;
        rl->last_ms = now_ms;
        rl->tokens = rl->capacity;
    } else if (now_ms < rl->last_ms) {
        rl->last_ms = now_ms;
    } else if (rl->refill_ms > 0) {
        uint64_t elapsed = now_ms - rl->last_ms;
        uint64_t add = elapsed / rl->refill_ms;
        if (add > 0) {
            uint64_t total = (uint64_t)rl->tokens + add;
            rl->tokens = total > rl->capacity ? rl->capacity : (uint32_t)total;
            rl->last_ms += add * rl->refill_ms;
        }
    }
    if (rl->tokens == 0) {
        return 0;
    }
    rl->tokens--;
    return 1;
}
