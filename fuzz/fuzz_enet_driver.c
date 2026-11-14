/* Compile the same patched, pinned ENet parser with deterministic socket I/O.
 * Socket receive is replaced below the parser: all packet validation, peer
 * state transitions, fragments and ACK handling remain upstream ENet code. */
#include <enet/enet.h>
#include <string.h>
#include <stdlib.h>

static const unsigned char* ge_fuzz_data;
static size_t ge_fuzz_size;
static int ge_fuzz_pending;

static int ge_fuzz_receive(ENetSocket socket, ENetAddress* address, ENetBuffer* buffers,
                           size_t bufferCount)
{
    (void)socket;
    if (!ge_fuzz_pending || bufferCount == 0 || buffers[0].dataLength < ge_fuzz_size)
        return 0;
    ge_fuzz_pending = 0;
    address->host = ENET_HOST_TO_NET_32(0x7f000001);
    address->port = 29123;
    if (ge_fuzz_size) memcpy(buffers[0].data, ge_fuzz_data, ge_fuzz_size);
    return (int)ge_fuzz_size;
}
static int ge_fuzz_send(ENetSocket socket, const ENetAddress* address,
                        const ENetBuffer* buffers, size_t bufferCount)
{
    size_t size = 0;
    (void)socket;
    (void)address;
    for (size_t i = 0; i < bufferCount; ++i) size += buffers[i].dataLength;
    return (int)size;
}
#define enet_socket_receive ge_fuzz_receive
#define enet_socket_send ge_fuzz_send
#include "enet_protocol.c"
#undef enet_socket_receive
#undef enet_socket_send

void ge_fuzz_enet_datagram(const unsigned char* data, size_t size)
{
    /* A fresh bounded peer state per input; no actual datagram is sent. */
    ENetHost* host = enet_host_create(NULL, 2, 2, 0, 0);
    if (!host) abort();
    host->maximumPacketSize = 1200;
    host->maximumWaitingData = 16384;
    ge_fuzz_data = data;
    ge_fuzz_size = size;
    ge_fuzz_pending = 1;
    ENetEvent event;
    for (unsigned i = 0; i < 8 && enet_host_service(host, &event, 0) > 0; ++i)
        if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
    enet_host_destroy(host);
}
