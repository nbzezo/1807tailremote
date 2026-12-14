/* libFuzzer target: SDP offer parsing (input arrives from the browser via /api/offer). */
#include "tailrtc_internal.h"

#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 64 * 1024) return 0;
    char *sdp = (char *)malloc(size + 1);
    if (!sdp) return 0;
    memcpy(sdp, data, size);
    sdp[size] = '\0';

    tailrtc_sdp_offer_t offer;
    memset(&offer, 0, sizeof(offer));
    (void)tailrtc_sdp_parse_offer(sdp, &offer);
    memset(&offer, 0, sizeof(offer));
    (void)tailrtc_sdp_parse_offer_ex(sdp, "H265", &offer);
    memset(&offer, 0, sizeof(offer));
    (void)tailrtc_sdp_parse_offer_ex(sdp, "H264", &offer);

    free(sdp);
    return 0;
}
