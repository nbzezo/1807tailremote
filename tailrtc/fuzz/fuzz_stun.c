/* libFuzzer target: packet demux + STUN binding request/response handling (UDP from any peer). */
#include "tailrtc_internal.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    (void)tailrtc_demux_packet(data, size);

    struct sockaddr_in from;
    memset(&from, 0, sizeof(from));
    from.sin_family = AF_INET;
    from.sin_port = htons(50000);
    from.sin_addr.s_addr = htonl(0x7f000001u);

    tailrtc_stun_tx_t tx;
    memset(&tx, 0, sizeof(tx));
    if (size >= 20) memcpy(tx.id, data + 8, 12); /* lets the fuzzer reach the response path */
    memcpy(&tx.dest, &from, sizeof(from));

    uint8_t resp[1500];
    int is_req = 0, use_cand = 0, is_resp = 0, matched = -1, err = 0;
    (void)tailrtc_stun_handle_packet(data, size, (const struct sockaddr *)&from,
                                     "lufr", "local-password-0123456789",
                                     "rufr", "remote-password-0123456789",
                                     &tx, 1, resp, sizeof(resp),
                                     &is_req, &use_cand, &is_resp, &matched, &err);
    return 0;
}
