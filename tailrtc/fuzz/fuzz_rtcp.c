/* libFuzzer target: compound RTCP parsing and TWCC feedback into the bandwidth estimator. */
#include "tailrtc_internal.h"

#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    tailrtc_rtcp_fir_state_t fir;
    memset(&fir, 0, sizeof(fir));
    tailrtc_rtcp_events_t ev;
    memset(&ev, 0, sizeof(ev));
    tailrtc_rtcp_parse_compound(data, size, 0x11223344u, 1700000000000000ull, &fir, &ev);

    tailrtc_bwe_t *bwe = (tailrtc_bwe_t *)calloc(1, sizeof(*bwe));
    if (!bwe) return 0;
    tailrtc_bwe_init(bwe, 300000u, 50000000u);
    for (uint16_t seq = 0; seq < 64; ++seq) {
        tailrtc_bwe_on_packet_sent(bwe, seq, (int64_t)seq * 1000, 1200, 0);
    }
    uint32_t target = 0;
    (void)tailrtc_bwe_on_twcc_feedback(bwe, data, size, 100000, &target);
    if (ev.twcc_pkt && ev.twcc_len) {
        (void)tailrtc_bwe_on_twcc_feedback(bwe, ev.twcc_pkt, ev.twcc_len, 200000, &target);
    }
    free(bwe);
    return 0;
}
