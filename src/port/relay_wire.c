#include "port/relay_wire.h"

#include <string.h>

static const char k_code_alphabet[33] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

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

static int upper_alnum(char c, char *out)
{
    if (c >= 'a' && c <= 'z') {
        *out = (char)(c - 32);
        return 1;
    }
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
        *out = c;
        return 1;
    }
    return 0;
}

static int copy_code_upper(const char in[RELAY_CODE_LEN], char out[RELAY_CODE_LEN])
{
    int i;
    for (i = 0; i < RELAY_CODE_LEN; i++) {
        if (!upper_alnum(in[i], &out[i])) {
            return 0;
        }
    }
    return 1;
}

int sf_relay_is_room_code(const char *text, char out_upper[5])
{
    char tmp[5];
    int i;
    if (!text) {
        return 0;
    }
    for (i = 0; i < RELAY_CODE_LEN; i++) {
        if (!text[i] || !upper_alnum(text[i], &tmp[i])) {
            return 0;
        }
    }
    if (text[RELAY_CODE_LEN] != '\0') {
        return 0;
    }
    tmp[RELAY_CODE_LEN] = '\0';
    if (out_upper) {
        memcpy(out_upper, tmp, 5);
    }
    return 1;
}

void sf_relay_format_code(uint32_t rnd, char out[RELAY_CODE_LEN])
{
    int i;
    if (!out) {
        return;
    }
    for (i = 0; i < RELAY_CODE_LEN; i++) {
        out[i] = k_code_alphabet[(rnd >> (i * 5)) & 31u];
    }
}

int sf_relay_wire_encode(const SfRelayPacket *pkt, uint8_t *out, size_t cap)
{
    size_t total;
    size_t pos;
    uint8_t i;

    if (!pkt || !out) {
        return RELAY_WIRE_ERR_ARG;
    }
    if (pkt->type < RL_HOST_REQ || pkt->type > RL_ERR) {
        return RELAY_WIRE_ERR_TYPE;
    }
    if (cap < RELAY_HEADER_BYTES) {
        return RELAY_WIRE_ERR_SIZE;
    }

    put32(out, RELAY_MAGIC);
    out[4] = RELAY_VERSION;
    out[5] = pkt->type;

    switch (pkt->type) {
    case RL_HOST_REQ:
        if (cap < 15u) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.host_req.compat);
        out[10] = pkt->u.host_req.flags;
        put32(out + 11, pkt->u.host_req.client_nonce);
        return 15;
    case RL_HOST_OK:
        if (cap < 22u) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.host_ok.client_nonce);
        put32(out + 10, pkt->u.host_ok.session_id);
        put32(out + 14, pkt->u.host_ok.token);
        if (!copy_code_upper(pkt->u.host_ok.code, (char *)(out + 18))) {
            return RELAY_WIRE_ERR_VALUE;
        }
        return 22;
    case RL_JOIN_REQ:
        if (cap < 18u) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.join_req.compat);
        if (!copy_code_upper(pkt->u.join_req.code, (char *)(out + 10))) {
            return RELAY_WIRE_ERR_VALUE;
        }
        put32(out + 14, pkt->u.join_req.client_nonce);
        return 18;
    case RL_MATCHED:
        if (pkt->u.matched.role > 1u) {
            return RELAY_WIRE_ERR_VALUE;
        }
        if (pkt->u.matched.peer_af != 0 && pkt->u.matched.peer_af != 4 && pkt->u.matched.peer_af != 6) {
            return RELAY_WIRE_ERR_VALUE;
        }
        if (cap < 38u) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.matched.session_id);
        put32(out + 10, pkt->u.matched.my_token);
        put32(out + 14, pkt->u.matched.peer_token);
        out[18] = pkt->u.matched.role;
        out[19] = pkt->u.matched.peer_af;
        put16(out + 20, pkt->u.matched.peer_port);
        memcpy(out + 22, pkt->u.matched.peer_ip, 16);
        return 38;
    case RL_LIST_REQ:
        if (cap < 14u) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.list_req.compat);
        put32(out + 10, pkt->u.list_req.client_nonce);
        return 14;
    case RL_LIST_RESP:
        if (pkt->u.list_resp.count > RELAY_LIST_MAX) {
            return RELAY_WIRE_ERR_COUNT;
        }
        total = 11u + (size_t)pkt->u.list_resp.count * 6u;
        if (total > cap || total > RELAY_PACKET_MAX) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.list_resp.client_nonce);
        out[10] = pkt->u.list_resp.count;
        pos = 11u;
        for (i = 0; i < pkt->u.list_resp.count; i++) {
            if (!copy_code_upper(pkt->u.list_resp.entries[i].code, (char *)(out + pos))) {
                return RELAY_WIRE_ERR_VALUE;
            }
            put16(out + pos + 4, pkt->u.list_resp.entries[i].age_sec);
            pos += 6u;
        }
        return (int)total;
    case RL_KEEPALIVE:
    case RL_LEAVE:
    case RL_PUNCH:
    case RL_PUNCH_ACK:
        if (cap < 14u) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.session.session_id);
        put32(out + 10, pkt->u.session.token);
        return 14;
    case RL_DATA:
        if (pkt->u.data.payload_len == 0 || pkt->u.data.payload_len > RELAY_DATA_MAX) {
            return RELAY_WIRE_ERR_SIZE;
        }
        if (!pkt->u.data.payload) {
            return RELAY_WIRE_ERR_ARG;
        }
        total = RELAY_DATA_HEADER_BYTES + pkt->u.data.payload_len;
        if (total > cap || total > RELAY_PACKET_MAX) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.data.session_id);
        put32(out + 10, pkt->u.data.token);
        memcpy(out + RELAY_DATA_HEADER_BYTES, pkt->u.data.payload, pkt->u.data.payload_len);
        return (int)total;
    case RL_ERR:
        if (pkt->u.err.err_code < RL_ERR_NOT_FOUND || pkt->u.err.err_code > RL_ERR_VERSION) {
            return RELAY_WIRE_ERR_VALUE;
        }
        if (cap < 11u) {
            return RELAY_WIRE_ERR_SIZE;
        }
        put32(out + 6, pkt->u.err.client_nonce);
        out[10] = pkt->u.err.err_code;
        return 11;
    default:
        return RELAY_WIRE_ERR_TYPE;
    }
}

int sf_relay_wire_decode(const uint8_t *buf, size_t len, SfRelayPacket *out)
{
    uint8_t type;

    if (!buf || !out) {
        return RELAY_WIRE_ERR_ARG;
    }
    memset(out, 0, sizeof *out);

    if (len < RELAY_HEADER_BYTES) {
        return RELAY_WIRE_ERR_TRUNCATED;
    }
    if (len > RELAY_PACKET_MAX) {
        return RELAY_WIRE_ERR_SIZE;
    }
    if (get32(buf) != RELAY_MAGIC) {
        return RELAY_WIRE_ERR_MAGIC;
    }

    out->type = type = buf[5];
    if (buf[4] != RELAY_VERSION) {
        return RELAY_WIRE_ERR_VERSION;
    }

    switch (type) {
    case RL_HOST_REQ:
        if (len < 15u) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > 15u) {
            return RELAY_WIRE_ERR_TRAILING;
        }
        out->u.host_req.compat = get32(buf + 6);
        out->u.host_req.flags = buf[10];
        out->u.host_req.client_nonce = get32(buf + 11);
        return RELAY_WIRE_OK;
    case RL_HOST_OK:
        if (len < 22u) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > 22u) {
            return RELAY_WIRE_ERR_TRAILING;
        }
        out->u.host_ok.client_nonce = get32(buf + 6);
        out->u.host_ok.session_id = get32(buf + 10);
        out->u.host_ok.token = get32(buf + 14);
        if (!copy_code_upper((const char *)(buf + 18), out->u.host_ok.code)) {
            return RELAY_WIRE_ERR_VALUE;
        }
        return RELAY_WIRE_OK;
    case RL_JOIN_REQ:
        if (len < 18u) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > 18u) {
            return RELAY_WIRE_ERR_TRAILING;
        }
        out->u.join_req.compat = get32(buf + 6);
        if (!copy_code_upper((const char *)(buf + 10), out->u.join_req.code)) {
            return RELAY_WIRE_ERR_VALUE;
        }
        out->u.join_req.client_nonce = get32(buf + 14);
        return RELAY_WIRE_OK;
    case RL_MATCHED:
        if (len < 38u) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > 38u) {
            return RELAY_WIRE_ERR_TRAILING;
        }
        out->u.matched.session_id = get32(buf + 6);
        out->u.matched.my_token = get32(buf + 10);
        out->u.matched.peer_token = get32(buf + 14);
        out->u.matched.role = buf[18];
        out->u.matched.peer_af = buf[19];
        out->u.matched.peer_port = get16(buf + 20);
        memcpy(out->u.matched.peer_ip, buf + 22, 16);
        if (out->u.matched.role > 1u) {
            return RELAY_WIRE_ERR_VALUE;
        }
        if (out->u.matched.peer_af != 0 && out->u.matched.peer_af != 4 && out->u.matched.peer_af != 6) {
            return RELAY_WIRE_ERR_VALUE;
        }
        return RELAY_WIRE_OK;
    case RL_LIST_REQ:
        if (len < 14u) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > 14u) {
            return RELAY_WIRE_ERR_TRAILING;
        }
        out->u.list_req.compat = get32(buf + 6);
        out->u.list_req.client_nonce = get32(buf + 10);
        return RELAY_WIRE_OK;
    case RL_LIST_RESP: {
        uint8_t count;
        uint8_t i;
        size_t expected;
        size_t pos;
        if (len < 11u) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        count = buf[10];
        if (count > RELAY_LIST_MAX) {
            return RELAY_WIRE_ERR_COUNT;
        }
        expected = 11u + (size_t)count * 6u;
        if (len < expected) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > expected) {
            return RELAY_WIRE_ERR_TRAILING;
        }
        out->u.list_resp.client_nonce = get32(buf + 6);
        out->u.list_resp.count = count;
        pos = 11u;
        for (i = 0; i < count; i++) {
            if (!copy_code_upper((const char *)(buf + pos), out->u.list_resp.entries[i].code)) {
                return RELAY_WIRE_ERR_VALUE;
            }
            out->u.list_resp.entries[i].age_sec = get16(buf + pos + 4);
            pos += 6u;
        }
        return RELAY_WIRE_OK;
    }
    case RL_KEEPALIVE:
    case RL_LEAVE:
    case RL_PUNCH:
    case RL_PUNCH_ACK:
        if (len < 14u) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > 14u) {
            return RELAY_WIRE_ERR_TRAILING;
        }
        out->u.session.session_id = get32(buf + 6);
        out->u.session.token = get32(buf + 10);
        return RELAY_WIRE_OK;
    case RL_DATA:
        if (len <= RELAY_DATA_HEADER_BYTES) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > RELAY_DATA_HEADER_BYTES + RELAY_DATA_MAX) {
            return RELAY_WIRE_ERR_SIZE;
        }
        out->u.data.session_id = get32(buf + 6);
        out->u.data.token = get32(buf + 10);
        out->u.data.payload = buf + RELAY_DATA_HEADER_BYTES;
        out->u.data.payload_len = len - RELAY_DATA_HEADER_BYTES;
        return RELAY_WIRE_OK;
    case RL_ERR:
        if (len < 11u) {
            return RELAY_WIRE_ERR_TRUNCATED;
        }
        if (len > 11u) {
            return RELAY_WIRE_ERR_TRAILING;
        }
        out->u.err.client_nonce = get32(buf + 6);
        out->u.err.err_code = buf[10];
        if (out->u.err.err_code < RL_ERR_NOT_FOUND || out->u.err.err_code > RL_ERR_VERSION) {
            return RELAY_WIRE_ERR_VALUE;
        }
        return RELAY_WIRE_OK;
    default:
        return RELAY_WIRE_ERR_TYPE;
    }
}
