#ifndef SF_PORT_NET_WIRE_H
#define SF_PORT_NET_WIRE_H

#include "port/pad.h"

#include <stddef.h>
#include <stdint.h>

#define NET_MAGIC 0x504E3353u /* "S3NP" */
#define NET_VERSION 1
#define SEND_MAX 40
#define PAD_BYTES 27
#define NET_HEADER_BYTES 9
#define NET_PACKET_MAX 1400
#define NET_DELAY_MAX 8

enum {
    PK_HELLO = 1,
    PK_WELCOME = 2,
    PK_REJECT = 3,
    PK_INPUT = 4,
    PK_BYE = 5
};

enum {
    REJ_VERSION = 1,
    REJ_DATA = 2,
    REJ_IMAGE = 3,
    REJ_BUSY = 4
};

enum {
    NET_WIRE_OK = 0,
    NET_WIRE_ERR_ARG = -1,
    NET_WIRE_ERR_TRUNCATED = -2,
    NET_WIRE_ERR_SIZE = -3,
    NET_WIRE_ERR_MAGIC = -4,
    NET_WIRE_ERR_TYPE = -5,
    NET_WIRE_ERR_VERSION = -6,
    NET_WIRE_ERR_COUNT = -7,
    NET_WIRE_ERR_TRAILING = -8,
    NET_WIRE_ERR_VALUE = -9
};

typedef struct SfNetWireSizes {
    size_t hello_pad;
    size_t welcome_save;
    size_t welcome_dir;
} SfNetWireSizes;

typedef struct SfNetHello {
    uint32_t compat;
    uint8_t version;
    uint8_t flags;
    const uint8_t *guest_pad;
    size_t guest_pad_len;
} SfNetHello;

typedef struct SfNetWelcome {
    uint8_t delay;
    uint8_t japanese;
    const uint8_t *save_data;
    size_t save_len;
    const uint8_t *dir_data;
    size_t dir_len;
} SfNetWelcome;

typedef struct SfNetReject {
    uint8_t reason;
} SfNetReject;

typedef struct SfNetInput {
    uint32_t first;
    uint8_t count;
    XbGamepad pads[SEND_MAX];
    uint32_t ack;
    uint32_t frame;
    uint32_t hash_frame;
    uint32_t hash_val;
    uint32_t ts;
    uint32_t echo;
} SfNetInput;

typedef struct SfNetPacket {
    uint8_t type;
    uint32_t nonce;
    union {
        SfNetHello hello;
        SfNetWelcome welcome;
        SfNetReject reject;
        SfNetInput input;
    } u;
} SfNetPacket;

typedef struct SfNetRateLimit {
    uint64_t last_ms;
    uint32_t tokens;
    uint32_t capacity;
    uint64_t refill_ms;
    int initialized;
} SfNetRateLimit;

void sf_net_pad_put(uint8_t *out, const XbGamepad *pad);
void sf_net_pad_get(XbGamepad *pad, const uint8_t *in);
int sf_net_pad_same(const XbGamepad *a, const XbGamepad *b);
void sf_net_pad_neutral(XbGamepad *pad);

int sf_net_wire_encode(const SfNetPacket *pkt, uint8_t *out, size_t cap);
int sf_net_wire_decode(const uint8_t *buf, size_t len, SfNetPacket *out);
int sf_net_wire_decode_sized(const uint8_t *buf, size_t len, const SfNetWireSizes *sizes, SfNetPacket *out);

int sf_net_parse_addr(const char *text, int default_port, char *host_out, size_t host_cap, int *port_out);

void sf_net_rate_limit_init(SfNetRateLimit *rl, uint32_t capacity, uint64_t refill_ms);
int sf_net_rate_limit_allow(SfNetRateLimit *rl, uint64_t now_ms);

#endif
