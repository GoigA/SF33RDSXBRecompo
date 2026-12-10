#include "port/relay_wire.h"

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

static void test_room_codes(void)
{
    char upper[5];
    char gen[RELAY_CODE_LEN];
    int i;

    expect(sf_relay_is_room_code("k7p2", upper) == 1, "lowercase room code accepted");
    expect(strcmp(upper, "K7P2") == 0, "room code uppercased");
    expect(sf_relay_is_room_code("AB3Z", upper) == 1, "uppercase room code accepted");
    expect(sf_relay_is_room_code("abc", upper) == 0, "short code rejected");
    expect(sf_relay_is_room_code("abcde", upper) == 0, "long code rejected");
    expect(sf_relay_is_room_code("1.23", upper) == 0, "dotted IP fragment rejected");
    expect(sf_relay_is_room_code("ab-c", upper) == 0, "hyphen rejected");
    expect(sf_relay_is_room_code(NULL, upper) == 0, "null code rejected");

    sf_relay_format_code(0x13579BDFu, gen);
    for (i = 0; i < RELAY_CODE_LEN; i++) {
        expect((gen[i] >= 'A' && gen[i] <= 'Z') || (gen[i] >= '2' && gen[i] <= '9'), "generated char valid");
        expect(gen[i] != '0' && gen[i] != 'O' && gen[i] != '1' && gen[i] != 'I', "ambiguous chars omitted");
    }
}

static void test_roundtrip_all_packets(void)
{
    uint8_t buf[RELAY_PACKET_MAX];
    SfRelayPacket tx;
    SfRelayPacket rx;
    uint8_t payload[96];
    int n;
    int i;

    for (i = 0; i < (int)sizeof payload; i++) {
        payload[i] = (uint8_t)(i * 3 + 7);
    }

    /* RL_HOST_REQ */
    memset(&tx, 0, sizeof tx);
    tx.type = RL_HOST_REQ;
    tx.u.host_req.compat = 0xDEADBEEFu;
    tx.u.host_req.flags = 1;
    tx.u.host_req.client_nonce = 0x11223344u;
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == 15, "host_req len");
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "host_req decode");
    expect(rx.type == RL_HOST_REQ && rx.u.host_req.compat == 0xDEADBEEFu &&
               rx.u.host_req.flags == 1 && rx.u.host_req.client_nonce == 0x11223344u,
           "host_req fields");

    /* RL_HOST_OK */
    memset(&tx, 0, sizeof tx);
    tx.type = RL_HOST_OK;
    tx.u.host_ok.client_nonce = 0x11223344u;
    tx.u.host_ok.session_id = 0x55667788u;
    tx.u.host_ok.token = 0x99AABBCCu;
    memcpy(tx.u.host_ok.code, "k7p2", 4);
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == 22, "host_ok len");
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "host_ok decode");
    expect(rx.type == RL_HOST_OK && rx.u.host_ok.session_id == 0x55667788u &&
               rx.u.host_ok.token == 0x99AABBCCu && memcmp(rx.u.host_ok.code, "K7P2", 4) == 0,
           "host_ok fields");

    /* RL_JOIN_REQ */
    memset(&tx, 0, sizeof tx);
    tx.type = RL_JOIN_REQ;
    tx.u.join_req.compat = 0xCAFEBABEu;
    memcpy(tx.u.join_req.code, "w9x4", 4);
    tx.u.join_req.client_nonce = 0x22334455u;
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == 18, "join_req len");
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "join_req decode");
    expect(rx.type == RL_JOIN_REQ && rx.u.join_req.compat == 0xCAFEBABEu &&
               memcmp(rx.u.join_req.code, "W9X4", 4) == 0 && rx.u.join_req.client_nonce == 0x22334455u,
           "join_req fields");

    /* RL_MATCHED */
    memset(&tx, 0, sizeof tx);
    tx.type = RL_MATCHED;
    tx.u.matched.session_id = 0x01020304u;
    tx.u.matched.my_token = 0x11112222u;
    tx.u.matched.peer_token = 0x33334444u;
    tx.u.matched.role = 1;
    tx.u.matched.peer_af = 6;
    tx.u.matched.peer_port = 33133;
    for (i = 0; i < 16; i++) {
        tx.u.matched.peer_ip[i] = (uint8_t)(0x20 + i);
    }
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == 38, "matched len");
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "matched decode");
    expect(rx.type == RL_MATCHED && rx.u.matched.session_id == 0x01020304u &&
               rx.u.matched.my_token == 0x11112222u && rx.u.matched.peer_token == 0x33334444u &&
               rx.u.matched.role == 1 && rx.u.matched.peer_af == 6 && rx.u.matched.peer_port == 33133 &&
               memcmp(rx.u.matched.peer_ip, tx.u.matched.peer_ip, 16) == 0,
           "matched fields");

    /* RL_LIST_REQ */
    memset(&tx, 0, sizeof tx);
    tx.type = RL_LIST_REQ;
    tx.u.list_req.compat = 0x12345678u;
    tx.u.list_req.client_nonce = 0x87654321u;
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == 14, "list_req len");
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "list_req decode");
    expect(rx.type == RL_LIST_REQ && rx.u.list_req.compat == 0x12345678u &&
               rx.u.list_req.client_nonce == 0x87654321u,
           "list_req fields");

    /* RL_LIST_RESP */
    memset(&tx, 0, sizeof tx);
    tx.type = RL_LIST_RESP;
    tx.u.list_resp.client_nonce = 0x87654321u;
    tx.u.list_resp.count = 2;
    memcpy(tx.u.list_resp.entries[0].code, "ABCD", 4);
    tx.u.list_resp.entries[0].age_sec = 5;
    memcpy(tx.u.list_resp.entries[1].code, "ef78", 4);
    tx.u.list_resp.entries[1].age_sec = 12;
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == 23, "list_resp len");
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "list_resp decode");
    expect(rx.type == RL_LIST_RESP && rx.u.list_resp.count == 2 &&
               memcmp(rx.u.list_resp.entries[0].code, "ABCD", 4) == 0 && rx.u.list_resp.entries[0].age_sec == 5 &&
               memcmp(rx.u.list_resp.entries[1].code, "EF78", 4) == 0 && rx.u.list_resp.entries[1].age_sec == 12,
           "list_resp fields");

    /* Session control packets: RL_KEEPALIVE, RL_LEAVE, RL_PUNCH, RL_PUNCH_ACK */
    {
        static const uint8_t k_types[4] = { RL_KEEPALIVE, RL_LEAVE, RL_PUNCH, RL_PUNCH_ACK };
        for (i = 0; i < 4; i++) {
            memset(&tx, 0, sizeof tx);
            tx.type = k_types[i];
            tx.u.session.session_id = 0xAABBCCDDu + (uint32_t)i;
            tx.u.session.token = 0x11223344u + (uint32_t)i;
            n = sf_relay_wire_encode(&tx, buf, sizeof buf);
            expect(n == 14, "session packet len");
            expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "session packet decode");
            expect(rx.type == k_types[i] && rx.u.session.session_id == tx.u.session.session_id &&
                       rx.u.session.token == tx.u.session.token,
                   "session packet fields");
        }
    }

    /* RL_DATA */
    memset(&tx, 0, sizeof tx);
    tx.type = RL_DATA;
    tx.u.data.session_id = 0x55667788u;
    tx.u.data.token = 0x13572468u;
    tx.u.data.payload = payload;
    tx.u.data.payload_len = sizeof payload;
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == RELAY_DATA_HEADER_BYTES + (int)sizeof payload, "data len");
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "data decode");
    expect(rx.type == RL_DATA && rx.u.data.session_id == 0x55667788u && rx.u.data.token == 0x13572468u &&
               rx.u.data.payload_len == sizeof payload && memcmp(rx.u.data.payload, payload, sizeof payload) == 0,
           "data payload");

    /* RL_ERR */
    memset(&tx, 0, sizeof tx);
    tx.type = RL_ERR;
    tx.u.err.client_nonce = 0x99887766u;
    tx.u.err.err_code = RL_ERR_COMPAT;
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == 11, "err len");
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_OK, "err decode");
    expect(rx.type == RL_ERR && rx.u.err.client_nonce == 0x99887766u && rx.u.err.err_code == RL_ERR_COMPAT,
           "err fields");
}

static void test_malformed(void)
{
    uint8_t buf[RELAY_PACKET_MAX + 8];
    SfRelayPacket tx;
    SfRelayPacket rx;
    int n;

    expect(sf_relay_wire_decode(NULL, 10, &rx) == RELAY_WIRE_ERR_ARG, "null buf rejected");
    expect(sf_relay_wire_decode(buf, 10, NULL) == RELAY_WIRE_ERR_ARG, "null out rejected");
    expect(sf_relay_wire_decode(buf, RELAY_HEADER_BYTES - 1, &rx) == RELAY_WIRE_ERR_TRUNCATED, "short header");

    memset(&tx, 0, sizeof tx);
    tx.type = RL_HOST_REQ;
    tx.u.host_req.compat = 1;
    tx.u.host_req.flags = 1;
    tx.u.host_req.client_nonce = 2;
    n = sf_relay_wire_encode(&tx, buf, sizeof buf);
    expect(n == 15, "valid baseline");

    buf[0] ^= 0xFF;
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_ERR_MAGIC, "bad magic");
    buf[0] ^= 0xFF;

    buf[4] = RELAY_VERSION + 1;
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_ERR_VERSION, "bad version");
    buf[4] = RELAY_VERSION;

    buf[5] = 99;
    expect(sf_relay_wire_decode(buf, (size_t)n, &rx) == RELAY_WIRE_ERR_TYPE, "bad type");
    buf[5] = RL_HOST_REQ;

    expect(sf_relay_wire_decode(buf, (size_t)(n - 1), &rx) == RELAY_WIRE_ERR_TRUNCATED, "truncated payload");
    buf[n] = 0;
    expect(sf_relay_wire_decode(buf, (size_t)(n + 1), &rx) == RELAY_WIRE_ERR_TRAILING, "trailing byte");

    memset(&tx, 0, sizeof tx);
    tx.type = RL_ERR;
    tx.u.err.client_nonce = 1;
    tx.u.err.err_code = 99;
    expect(sf_relay_wire_encode(&tx, buf, sizeof buf) == RELAY_WIRE_ERR_VALUE, "bad err_code encode");

    memset(&tx, 0, sizeof tx);
    tx.type = RL_LIST_RESP;
    tx.u.list_resp.count = RELAY_LIST_MAX + 1;
    expect(sf_relay_wire_encode(&tx, buf, sizeof buf) == RELAY_WIRE_ERR_COUNT, "bad list count encode");
}

int main(void)
{
    test_room_codes();
    test_roundtrip_all_packets();
    test_malformed();
    return s_fail ? 1 : 0;
}
