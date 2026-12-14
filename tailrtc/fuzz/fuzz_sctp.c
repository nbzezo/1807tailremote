/* libFuzzer target: SCTP-over-DTLS association + DCEP. The input is split into packets
 * (2-byte big-endian length prefix each) and every packet gets a valid CRC32c so the fuzzer
 * reaches chunk parsing instead of stopping at the checksum. */
#include "tailrtc_internal.h"

#include <string.h>

static int send_cb(void *ctx, const uint8_t *buf, size_t len) { (void)ctx; (void)buf; return (int)len; }
static void open_cb(void *ctx, uint16_t sid, const char *label) { (void)ctx; (void)sid; (void)label; }
static void msg_cb(void *ctx, uint16_t sid, uint32_t ppid, const uint8_t *d, size_t len)
{
    (void)ctx; (void)sid; (void)ppid; (void)d; (void)len;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) return 0;
    tailrtc_sctp_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.local_port = 5000;
    cfg.remote_port = 5000;
    cfg.is_client = data[0] & 1;
    cfg.send_cb = send_cb;
    cfg.on_dc_open = open_cb;
    cfg.on_dc_message = msg_cb;
    tailrtc_sctp_t *sctp = tailrtc_sctp_create(&cfg);
    if (!sctp) return 0;
    uint64_t now = 1000;
    tailrtc_sctp_start(sctp, now);

    static uint8_t pkt[65536];
    size_t off = 1;
    while (off + 2 <= size) {
        size_t len = ((size_t)data[off] << 8) | data[off + 1];
        off += 2;
        if (len > size - off) len = size - off;
        memcpy(pkt, data + off, len);
        off += len;
        if (len >= 12) {
            put_le32(pkt + 8, 0);
            /* CRC32c over the packet with the checksum field zeroed (RFC 4960 appendix B). */
            uint32_t crc = tailrtc_crc32c(pkt, len);
            put_le32(pkt + 8, crc);
        }
        (void)tailrtc_sctp_feed_packet(sctp, pkt, len, now);
        now += 10;
        tailrtc_sctp_tick(sctp, now);
    }
    tailrtc_sctp_destroy(sctp);
    return 0;
}
