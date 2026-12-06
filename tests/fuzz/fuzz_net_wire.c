#include "port/net_wire.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *Data, size_t Size)
{
    SfNetPacket pkt;
    uint8_t reenc[NET_PACKET_MAX];
    SfNetWireSizes sizes;
    char addr_buf[257];
    char host[128];
    int port = 0;

    if (sf_net_wire_decode(Data, Size, &pkt) == NET_WIRE_OK) {
        (void)sf_net_wire_encode(&pkt, reenc, sizeof reenc);
    }

    sizes.hello_pad = PAD_BYTES;
    sizes.welcome_save = 64;
    sizes.welcome_dir = 32;
    (void)sf_net_wire_decode_sized(Data, Size, &sizes, &pkt);

    if (Size >= 3) {
        sizes.hello_pad = (size_t)Data[0] * 8u;
        sizes.welcome_save = (size_t)Data[1] * 8u;
        sizes.welcome_dir = (size_t)Data[2] * 8u;
        (void)sf_net_wire_decode_sized(Data, Size, &sizes, &pkt);
    }

    if (Size > 0 && Size < sizeof addr_buf) {
        memcpy(addr_buf, Data, Size);
        addr_buf[Size] = '\0';
        (void)sf_net_parse_addr(addr_buf, 33133, host, sizeof host, &port);
    }

    if (Size >= PAD_BYTES) {
        XbGamepad pad;
        uint8_t pad_out[PAD_BYTES];
        sf_net_pad_get(&pad, Data);
        sf_net_pad_put(pad_out, &pad);
        (void)sf_net_pad_same(&pad, &pad);
    }

    return 0;
}
