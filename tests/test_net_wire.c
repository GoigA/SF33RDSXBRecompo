#include "port/net_wire.h"

#include <stdio.h>
#include <string.h>

static int s_fail;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "fail: %s\n", msg);
        s_fail = 1;
    }
}

static void test_pad_codec(void)
{
    XbGamepad a;
    XbGamepad b;
    uint8_t raw[PAD_BYTES];

    sf_net_pad_neutral(&a);
    expect(a.connected == 1 && a.buttons == 0, "neutral pad defaults");

    a.buttons = XB_DPAD_UP | XB_START | XB_LTHUMB;
    a.analog[XB_A] = 255;
    a.analog[XB_RTRIG] = 128;
    a.lx = -0.75f;
    a.ly = 0.5f;
    a.rx = 0.25f;
    a.ry = -1.0f;

    sf_net_pad_put(raw, &a);
    sf_net_pad_get(&b, raw);
    expect(sf_net_pad_same(&a, &b), "pad round-trip matches");

    b.buttons ^= XB_BACK;
    expect(!sf_net_pad_same(&a, &b), "pad difference detected");
}

static void test_roundtrip_all_packets(void)
{
    uint8_t buf[NET_PACKET_MAX];
    SfNetPacket tx;
    SfNetPacket rx;
    SfNetWireSizes sizes;
    uint8_t guest_pad[16];
    uint8_t save_buf[64];
    uint8_t dir_buf[32];
    int n;
    int i;

    for (i = 0; i < (int)sizeof guest_pad; i++) {
        guest_pad[i] = (uint8_t)(0x10 + i);
    }
    for (i = 0; i < (int)sizeof save_buf; i++) {
        save_buf[i] = (uint8_t)(0x40 + i);
    }
    for (i = 0; i < (int)sizeof dir_buf; i++) {
        dir_buf[i] = (uint8_t)(0xA0 + i);
    }
    sizes.hello_pad = sizeof guest_pad;
    sizes.welcome_save = sizeof save_buf;
    sizes.welcome_dir = sizeof dir_buf;

    /* PK_HELLO */
    memset(&tx, 0, sizeof tx);
    tx.type = PK_HELLO;
    tx.nonce = 0x12345678u;
    tx.u.hello.compat = 0xCAFEBABEu;
    tx.u.hello.version = NET_VERSION;
    tx.u.hello.flags = 0;
    tx.u.hello.guest_pad = guest_pad;
    tx.u.hello.guest_pad_len = sizeof guest_pad;
    n = sf_net_wire_encode(&tx, buf, sizeof buf);
    expect(n == 15 + (int)sizeof guest_pad, "hello encoded length");
    expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_OK, "hello unsized decode");
    expect(rx.type == PK_HELLO && rx.nonce == 0x12345678u, "hello header");
    expect(rx.u.hello.compat == 0xCAFEBABEu && rx.u.hello.version == NET_VERSION, "hello fields");
    expect(rx.u.hello.guest_pad_len == sizeof guest_pad &&
               memcmp(rx.u.hello.guest_pad, guest_pad, sizeof guest_pad) == 0,
           "hello guest_pad");
    expect(sf_net_wire_decode_sized(buf, (size_t)n, &sizes, &rx) == NET_WIRE_OK, "hello sized decode");

    /* PK_WELCOME */
    memset(&tx, 0, sizeof tx);
    tx.type = PK_WELCOME;
    tx.nonce = 0x89ABCDEFu;
    tx.u.welcome.delay = 3;
    tx.u.welcome.japanese = 1;
    tx.u.welcome.save_data = save_buf;
    tx.u.welcome.save_len = sizeof save_buf;
    tx.u.welcome.dir_data = dir_buf;
    tx.u.welcome.dir_len = sizeof dir_buf;
    n = sf_net_wire_encode(&tx, buf, sizeof buf);
    expect(n == 11 + (int)sizeof save_buf + (int)sizeof dir_buf, "welcome encoded length");
    expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_OK, "welcome unsized decode");
    expect(rx.u.welcome.delay == 3 && rx.u.welcome.japanese == 1, "welcome flags");
    expect(rx.u.welcome.save_len == sizeof save_buf + sizeof dir_buf, "welcome unsized payload");
    expect(sf_net_wire_decode_sized(buf, (size_t)n, &sizes, &rx) == NET_WIRE_OK, "welcome sized decode");
    expect(rx.u.welcome.save_len == sizeof save_buf &&
               memcmp(rx.u.welcome.save_data, save_buf, sizeof save_buf) == 0,
           "welcome save payload");
    expect(rx.u.welcome.dir_len == sizeof dir_buf &&
               memcmp(rx.u.welcome.dir_data, dir_buf, sizeof dir_buf) == 0,
           "welcome dir payload");

    /* PK_REJECT */
    for (i = REJ_VERSION; i <= REJ_BUSY; i++) {
        memset(&tx, 0, sizeof tx);
        tx.type = PK_REJECT;
        tx.nonce = 0x55AA1122u;
        tx.u.reject.reason = (uint8_t)i;
        n = sf_net_wire_encode(&tx, buf, sizeof buf);
        expect(n == 10, "reject encoded length");
        expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_OK, "reject decode");
        expect(rx.type == PK_REJECT && rx.nonce == 0x55AA1122u && rx.u.reject.reason == (uint8_t)i,
               "reject reason matches");
    }

    /* PK_INPUT (0, 3, and SEND_MAX pads) */
    {
        static const uint8_t k_counts[3] = { 0, 3, SEND_MAX };
        int c;
        for (c = 0; c < 3; c++) {
            uint8_t cnt = k_counts[c];
            memset(&tx, 0, sizeof tx);
            tx.type = PK_INPUT;
            tx.nonce = 0x77778888u;
            tx.u.input.first = 700u + (uint32_t)c;
            tx.u.input.count = cnt;
            for (i = 0; i < cnt; i++) {
                sf_net_pad_neutral(&tx.u.input.pads[i]);
                tx.u.input.pads[i].buttons = (uint16_t)(i + 1);
                tx.u.input.pads[i].analog[0] = (uint8_t)(i * 3);
                tx.u.input.pads[i].lx = (float)i * 0.02f;
            }
            tx.u.input.ack = 699u;
            tx.u.input.frame = 740u;
            tx.u.input.hash_frame = 720u;
            tx.u.input.hash_val = 0xDEADBEEFu;
            tx.u.input.ts = 10001u;
            tx.u.input.echo = 9980u;
            n = sf_net_wire_encode(&tx, buf, sizeof buf);
            expect(n == 38 + (int)cnt * PAD_BYTES, "input encoded length");
            expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_OK, "input decode");
            expect(rx.u.input.first == tx.u.input.first && rx.u.input.count == cnt, "input header");
            expect(rx.u.input.ack == 699u && rx.u.input.frame == 740u &&
                       rx.u.input.hash_frame == 720u && rx.u.input.hash_val == 0xDEADBEEFu &&
                       rx.u.input.ts == 10001u && rx.u.input.echo == 9980u,
                   "input footer");
            for (i = 0; i < cnt; i++) {
                expect(sf_net_pad_same(&tx.u.input.pads[i], &rx.u.input.pads[i]), "input pad round-trip");
            }
        }
    }

    /* PK_BYE */
    memset(&tx, 0, sizeof tx);
    tx.type = PK_BYE;
    tx.nonce = 0x01020304u;
    n = sf_net_wire_encode(&tx, buf, sizeof buf);
    expect(n == NET_HEADER_BYTES, "bye encoded length");
    expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_OK, "bye decode");
    expect(rx.type == PK_BYE && rx.nonce == 0x01020304u, "bye fields");
}

static void test_malformed_and_bounds(void)
{
    uint8_t buf[NET_PACKET_MAX + 16];
    SfNetPacket tx;
    SfNetPacket rx;
    SfNetWireSizes sizes = { 16, 64, 32 };
    uint8_t pad16[16];
    uint8_t save64[64];
    uint8_t dir32[32];
    int n;

    memset(pad16, 1, sizeof pad16);
    memset(save64, 2, sizeof save64);
    memset(dir32, 3, sizeof dir32);

    memset(&tx, 0, sizeof tx);
    /* Null arguments and short/oversized packets */
    expect(sf_net_wire_decode(NULL, 9, &rx) == NET_WIRE_ERR_ARG, "decode rejects NULL buf");
    expect(sf_net_wire_decode(buf, 9, NULL) == NET_WIRE_ERR_ARG, "decode rejects NULL out");
    expect(sf_net_wire_encode(NULL, buf, sizeof buf) == NET_WIRE_ERR_ARG, "encode rejects NULL pkt");
    expect(sf_net_wire_encode(&tx, NULL, sizeof buf) == NET_WIRE_ERR_ARG, "encode rejects NULL out");

    memset(buf, 0, sizeof buf);
    expect(sf_net_wire_decode(buf, 0, &rx) == NET_WIRE_ERR_TRUNCATED, "empty packet rejected");
    expect(sf_net_wire_decode(buf, 8, &rx) == NET_WIRE_ERR_TRUNCATED, "8-byte packet rejected");
    expect(sf_net_wire_decode(buf, NET_PACKET_MAX + 1, &rx) == NET_WIRE_ERR_SIZE, "oversized packet rejected");

    /* Wrong magic and unknown type */
    memset(&tx, 0, sizeof tx);
    tx.type = PK_BYE;
    tx.nonce = 42u;
    n = sf_net_wire_encode(&tx, buf, sizeof buf);
    expect(n == 9, "bye baseline");
    buf[0] ^= 0xFFu;
    expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_ERR_MAGIC, "bad magic rejected");
    buf[0] ^= 0xFFu;
    buf[4] = 0;
    expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_ERR_TYPE, "type 0 rejected");
    buf[4] = 99;
    expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_ERR_TYPE, "type 99 rejected");
    buf[4] = PK_BYE;
    expect(sf_net_wire_decode(buf, (size_t)(n + 1), &rx) == NET_WIRE_ERR_TRAILING, "bye trailing byte rejected");

    /* PK_HELLO bad version, truncated, trailing */
    memset(&tx, 0, sizeof tx);
    tx.type = PK_HELLO;
    tx.nonce = 0xAAu;
    tx.u.hello.compat = 1u;
    tx.u.hello.version = NET_VERSION;
    tx.u.hello.guest_pad = pad16;
    tx.u.hello.guest_pad_len = sizeof pad16;
    n = sf_net_wire_encode(&tx, buf, sizeof buf);
    expect(sf_net_wire_decode(buf, 14, &rx) == NET_WIRE_ERR_TRUNCATED, "hello header truncated");
    expect(sf_net_wire_decode_sized(buf, (size_t)(n - 1), &sizes, &rx) == NET_WIRE_ERR_TRUNCATED,
           "hello sized truncated");
    expect(sf_net_wire_decode_sized(buf, (size_t)(n + 1), &sizes, &rx) == NET_WIRE_ERR_TRAILING,
           "hello sized trailing");
    buf[13] = NET_VERSION + 1;
    expect(sf_net_wire_decode_sized(buf, (size_t)n, &sizes, &rx) == NET_WIRE_ERR_VERSION,
           "hello wrong version rejected");
    expect(rx.type == PK_HELLO && rx.nonce == 0xAAu, "hello bad version preserves nonce for reject");

    /* PK_WELCOME truncated, trailing, out-of-range values */
    memset(&tx, 0, sizeof tx);
    tx.type = PK_WELCOME;
    tx.nonce = 0xBBu;
    tx.u.welcome.delay = 2;
    tx.u.welcome.japanese = 0;
    tx.u.welcome.save_data = save64;
    tx.u.welcome.save_len = sizeof save64;
    tx.u.welcome.dir_data = dir32;
    tx.u.welcome.dir_len = sizeof dir32;
    n = sf_net_wire_encode(&tx, buf, sizeof buf);
    expect(sf_net_wire_decode(buf, 10, &rx) == NET_WIRE_ERR_TRUNCATED, "welcome header truncated");
    expect(sf_net_wire_decode_sized(buf, (size_t)(n - 1), &sizes, &rx) == NET_WIRE_ERR_TRUNCATED,
           "welcome sized truncated");
    expect(sf_net_wire_decode_sized(buf, (size_t)(n + 1), &sizes, &rx) == NET_WIRE_ERR_TRAILING,
           "welcome sized trailing");
    buf[9] = NET_DELAY_MAX + 1;
    expect(sf_net_wire_decode_sized(buf, (size_t)n, &sizes, &rx) == NET_WIRE_ERR_VALUE,
           "welcome out-of-range delay rejected");
    buf[9] = 2;
    buf[10] = 2;
    expect(sf_net_wire_decode_sized(buf, (size_t)n, &sizes, &rx) == NET_WIRE_ERR_VALUE,
           "welcome out-of-range language rejected");

    /* PK_REJECT bounds */
    memset(&tx, 0, sizeof tx);
    tx.type = PK_REJECT;
    tx.nonce = 0xCCu;
    tx.u.reject.reason = REJ_DATA;
    n = sf_net_wire_encode(&tx, buf, sizeof buf);
    expect(sf_net_wire_decode(buf, 9, &rx) == NET_WIRE_ERR_TRUNCATED, "reject truncated");
    expect(sf_net_wire_decode(buf, 11, &rx) == NET_WIRE_ERR_TRAILING, "reject trailing");
    buf[9] = 0;
    expect(sf_net_wire_decode(buf, 10, &rx) == NET_WIRE_ERR_VALUE, "reject reason 0 rejected");
    buf[9] = REJ_BUSY + 1;
    expect(sf_net_wire_decode(buf, 10, &rx) == NET_WIRE_ERR_VALUE, "reject reason > REJ_BUSY rejected");

    /* PK_INPUT count > SEND_MAX, truncated, trailing */
    memset(&tx, 0, sizeof tx);
    tx.type = PK_INPUT;
    tx.nonce = 0xDDu;
    tx.u.input.first = 10;
    tx.u.input.count = 2;
    n = sf_net_wire_encode(&tx, buf, sizeof buf);
    expect(sf_net_wire_decode(buf, 13, &rx) == NET_WIRE_ERR_TRUNCATED, "input header truncated");
    expect(sf_net_wire_decode(buf, (size_t)(n - 1), &rx) == NET_WIRE_ERR_TRUNCATED, "input body truncated");
    expect(sf_net_wire_decode(buf, (size_t)(n + 1), &rx) == NET_WIRE_ERR_TRAILING, "input trailing rejected");
    buf[13] = SEND_MAX + 1;
    expect(sf_net_wire_decode(buf, (size_t)n, &rx) == NET_WIRE_ERR_COUNT, "input count > SEND_MAX rejected");

    /* Encode validation */
    tx.u.input.count = SEND_MAX + 1;
    expect(sf_net_wire_encode(&tx, buf, sizeof buf) == NET_WIRE_ERR_COUNT, "encode rejects count > SEND_MAX");
    tx.u.input.count = 1;
    expect(sf_net_wire_encode(&tx, buf, 10) == NET_WIRE_ERR_SIZE, "encode rejects short cap");
}

static void test_addr_parsing(void)
{
    char host[128];
    int port = 0;

    expect(sf_net_parse_addr("1.2.3.4", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "1.2.3.4") == 0 && port == 33133,
           "ipv4 default port");
    expect(sf_net_parse_addr("1.2.3.4:40000", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "1.2.3.4") == 0 && port == 40000,
           "ipv4 explicit port");
    expect(sf_net_parse_addr("example.com", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "example.com") == 0 && port == 33133,
           "hostname default port");
    expect(sf_net_parse_addr("example.com:33133", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "example.com") == 0 && port == 33133,
           "hostname explicit port");
    expect(sf_net_parse_addr("[::1]:33133", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "::1") == 0 && port == 33133,
           "bracketed ipv6 loopback with port");
    expect(sf_net_parse_addr("[2001:db8::1]", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "2001:db8::1") == 0 && port == 33133,
           "bracketed ipv6 default port");
    expect(sf_net_parse_addr("[2001:db8::1]:45678", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "2001:db8::1") == 0 && port == 45678,
           "bracketed ipv6 explicit port");
    expect(sf_net_parse_addr("2001:db8::1", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "2001:db8::1") == 0 && port == 33133,
           "bare ipv6 default port");
    expect(sf_net_parse_addr("::1", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "::1") == 0 && port == 33133,
           "bare ipv6 loopback");
    expect(sf_net_parse_addr("[fe80::1%eth0]:33133", 33133, host, sizeof host, &port) == 0 &&
               strcmp(host, "fe80::1%eth0") == 0 && port == 33133,
           "bracketed ipv6 zone id");

    /* Invalid addresses */
    expect(sf_net_parse_addr(NULL, 33133, host, sizeof host, &port) != 0, "reject NULL text");
    expect(sf_net_parse_addr("", 33133, host, sizeof host, &port) != 0, "reject empty text");
    expect(sf_net_parse_addr(":33133", 33133, host, sizeof host, &port) != 0, "reject missing host");
    expect(sf_net_parse_addr("1.2.3.4:", 33133, host, sizeof host, &port) != 0, "reject empty port");
    expect(sf_net_parse_addr("1.2.3.4:0", 33133, host, sizeof host, &port) != 0, "reject port 0");
    expect(sf_net_parse_addr("1.2.3.4:65536", 33133, host, sizeof host, &port) != 0, "reject port > 65535");
    expect(sf_net_parse_addr("1.2.3.4:abc", 33133, host, sizeof host, &port) != 0, "reject non-numeric port");
    expect(sf_net_parse_addr("1.2.3.4:-1", 33133, host, sizeof host, &port) != 0, "reject negative port");
    expect(sf_net_parse_addr("[::1", 33133, host, sizeof host, &port) != 0, "reject unclosed bracket");
    expect(sf_net_parse_addr("[]", 33133, host, sizeof host, &port) != 0, "reject empty brackets");
    expect(sf_net_parse_addr("[1.2.3.4]", 33133, host, sizeof host, &port) != 0, "reject non-ipv6 brackets");
    expect(sf_net_parse_addr("[::1]foo", 33133, host, sizeof host, &port) != 0, "reject trailing after bracket");
    expect(sf_net_parse_addr("[::1]:0", 33133, host, sizeof host, &port) != 0, "reject bracketed port 0");
    expect(sf_net_parse_addr("1.2.3.4 :33133", 33133, host, sizeof host, &port) != 0, "reject whitespace");
    expect(sf_net_parse_addr("example.com", 33133, host, 4, &port) != 0, "reject host buffer too small");
}

static void test_rate_limiter(void)
{
    SfNetRateLimit rl;
    int i;

    sf_net_rate_limit_init(&rl, 3, 200);
    expect(sf_net_rate_limit_allow(&rl, 0) == 1, "allow 1 at t=0");
    expect(sf_net_rate_limit_allow(&rl, 0) == 1, "allow 2 at t=0");
    expect(sf_net_rate_limit_allow(&rl, 0) == 1, "allow 3 at t=0");
    expect(sf_net_rate_limit_allow(&rl, 0) == 0, "throttle 4 at t=0");
    expect(sf_net_rate_limit_allow(&rl, 199) == 0, "still throttled at t=199");
    expect(sf_net_rate_limit_allow(&rl, 200) == 1, "1 token refilled at t=200");
    expect(sf_net_rate_limit_allow(&rl, 200) == 0, "empty again at t=200");

    /* Refill capped at capacity after long idle */
    for (i = 0; i < 3; i++) {
        expect(sf_net_rate_limit_allow(&rl, 5000) == 1, "burst after idle");
    }
    expect(sf_net_rate_limit_allow(&rl, 5000) == 0, "throttled after burst cap");

    /* Backward clock jump does not grant extra tokens */
    expect(sf_net_rate_limit_allow(&rl, 1000) == 0, "clock rewind stays throttled");
    expect(sf_net_rate_limit_allow(&rl, 1200) == 1, "refill resumes after clock rewind");

    sf_net_rate_limit_init(&rl, 0, 100);
    expect(sf_net_rate_limit_allow(&rl, 100) == 0, "zero capacity denies");
}

int main(void)
{
    test_pad_codec();
    test_roundtrip_all_packets();
    test_malformed_and_bounds();
    test_addr_parsing();
    test_rate_limiter();
    if (s_fail) {
        return 1;
    }
    printf("test_net_wire: all tests passed\n");
    return 0;
}
