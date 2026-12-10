#include "port/relay_wire.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *Data, size_t Size)
{
    SfRelayPacket pkt;
    uint8_t reenc[RELAY_PACKET_MAX];
    char code_buf[8];

    if (sf_relay_wire_decode(Data, Size, &pkt) == RELAY_WIRE_OK) {
        (void)sf_relay_wire_encode(&pkt, reenc, sizeof reenc);
    }

    if (Size > 0 && Size < sizeof code_buf) {
        char upper[5];
        memcpy(code_buf, Data, Size);
        code_buf[Size] = '\0';
        (void)sf_relay_is_room_code(code_buf, upper);
    }

    if (Size >= 4) {
        char gen[RELAY_CODE_LEN];
        uint32_t rnd = (uint32_t)Data[0] | ((uint32_t)Data[1] << 8) | ((uint32_t)Data[2] << 16) |
                       ((uint32_t)Data[3] << 24);
        sf_relay_format_code(rnd, gen);
    }

    return 0;
}
