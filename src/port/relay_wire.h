#ifndef SF_PORT_RELAY_WIRE_H
#define SF_PORT_RELAY_WIRE_H

#include <stddef.h>
#include <stdint.h>

#define SF_RELAY_PORT 33135
/* Server the NETWORK page uses until the player sets another one. */
#define SF_RELAY_DEFAULT_SERVER "sf33rdsxb.duckdns.org"
#define RELAY_MAGIC 0x524C3353u /* "S3LR" */
#define RELAY_VERSION 1
#define RELAY_HEADER_BYTES 6
#define RELAY_CODE_LEN 4
#define RELAY_LIST_MAX 16
#define RELAY_DATA_HEADER_BYTES 14
#define RELAY_DATA_MAX 1400
#define RELAY_PACKET_MAX 1420

enum {
    RL_HOST_REQ = 1,
    RL_HOST_OK = 2,
    RL_JOIN_REQ = 3,
    RL_MATCHED = 4,
    RL_LIST_REQ = 5,
    RL_LIST_RESP = 6,
    RL_KEEPALIVE = 7,
    RL_LEAVE = 8,
    RL_DATA = 9,
    RL_PUNCH = 10,
    RL_PUNCH_ACK = 11,
    RL_ERR = 12
};

enum {
    RL_ERR_NOT_FOUND = 1,
    RL_ERR_FULL = 2,
    RL_ERR_COMPAT = 3,
    RL_ERR_RATE = 4,
    RL_ERR_VERSION = 5
};

enum {
    RELAY_WIRE_OK = 0,
    RELAY_WIRE_ERR_ARG = -1,
    RELAY_WIRE_ERR_TRUNCATED = -2,
    RELAY_WIRE_ERR_SIZE = -3,
    RELAY_WIRE_ERR_MAGIC = -4,
    RELAY_WIRE_ERR_VERSION = -5,
    RELAY_WIRE_ERR_TYPE = -6,
    RELAY_WIRE_ERR_COUNT = -7,
    RELAY_WIRE_ERR_TRAILING = -8,
    RELAY_WIRE_ERR_VALUE = -9
};

typedef struct SfRelayListEntry {
    char code[RELAY_CODE_LEN];
    uint16_t age_sec;
} SfRelayListEntry;

typedef struct SfRelayPacket {
    uint8_t type;
    union {
        struct {
            uint32_t compat;
            uint8_t flags;
            uint32_t client_nonce;
        } host_req;
        struct {
            uint32_t client_nonce;
            uint32_t session_id;
            uint32_t token;
            char code[RELAY_CODE_LEN];
        } host_ok;
        struct {
            uint32_t compat;
            char code[RELAY_CODE_LEN];
            uint32_t client_nonce;
        } join_req;
        struct {
            uint32_t session_id;
            uint32_t my_token;
            uint32_t peer_token;
            uint8_t role; /* 0 = host, 1 = guest */
            uint8_t peer_af; /* 0 = none, 4 = IPv4, 6 = IPv6 */
            uint16_t peer_port;
            uint8_t peer_ip[16];
        } matched;
        struct {
            uint32_t compat;
            uint32_t client_nonce;
        } list_req;
        struct {
            uint32_t client_nonce;
            uint8_t count;
            SfRelayListEntry entries[RELAY_LIST_MAX];
        } list_resp;
        struct {
            uint32_t session_id;
            uint32_t token;
        } session; /* RL_KEEPALIVE, RL_LEAVE, RL_PUNCH, RL_PUNCH_ACK */
        struct {
            uint32_t session_id;
            uint32_t token;
            const uint8_t *payload;
            size_t payload_len;
        } data;
        struct {
            uint32_t client_nonce;
            uint8_t err_code;
        } err;
    } u;
} SfRelayPacket;

int sf_relay_wire_encode(const SfRelayPacket *pkt, uint8_t *out, size_t cap);
int sf_relay_wire_decode(const uint8_t *buf, size_t len, SfRelayPacket *out);

int sf_relay_is_room_code(const char *text, char out_upper[5]);
void sf_relay_format_code(uint32_t rnd, char out[RELAY_CODE_LEN]);

#endif
