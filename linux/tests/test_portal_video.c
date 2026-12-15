/* Exercise the real PipeWire buffer callback with synthetic buffer ownership.
 * Including the backend keeps these helpers private in production builds. */
#include <pipewire/pipewire.h>
#include <assert.h>
#include <string.h>
static struct pw_buffer *next_buffer;
static unsigned returned;
static struct pw_buffer *test_dequeue(struct pw_stream *stream) {
    (void)stream;
    struct pw_buffer *b = next_buffer;
    next_buffer = NULL;
    return b;
}
static int test_queue(struct pw_stream *stream, struct pw_buffer *b) {
    (void)stream; (void)b; ++returned; return 0;
}
#define pw_stream_dequeue_buffer test_dequeue
#define pw_stream_queue_buffer test_queue
#include "../src/tr_desktop_portal.c"

static unsigned frames;
static uint8_t expected[16];
static void receive_frame(const tr_frame_t *f, void *data) {
    (void)data;
    assert(f->width == 2 && f->height == 2);
    assert(f->drm_format == 0x34325258u);
    assert(!memcmp(f->shm_data, expected, 8));
    assert(!memcmp(f->shm_data + f->stride, expected + 8, 8));
    ++frames;
}

int main(void) {
    uint8_t pixels[32];
    for (unsigned i = 0; i < sizeof(pixels); ++i) pixels[i] = (uint8_t)i;
    memcpy(expected, pixels + 4, 8);
    memcpy(expected + 8, pixels + 16, 8);
    struct spa_chunk chunk = { .offset = 4, .size = 24, .stride = 12 };
    struct spa_data data = { .data = pixels, .maxsize = sizeof(pixels), .chunk = &chunk };
    struct spa_buffer buffer = { .n_datas = 1, .datas = &data };
    struct pw_buffer pw_buffer = { .buffer = &buffer };
    tr_capture_t c = { .on_frame = receive_frame, .fps = 60 };
    c.format.size.width = 2; c.format.size.height = 2;
    c.format.format = SPA_VIDEO_FORMAT_BGRx;
    atomic_store(&portal.active, true);
    next_buffer = &pw_buffer;
    video_process(&c);
    assert(frames == 1 && returned == 1);
    assert(c.last_size == 16 && c.last_frame.stride == 8);
    memset(pixels, 0, sizeof(pixels)); /* PipeWire reused its buffer. */
    c.last_pts = 0;
    repeat_static_frame(&c, 1);
    assert(frames == 2);
    /* Invalid offsets, row sizes and short buffers must never reach encoder. */
    chunk.offset = 33;
    next_buffer = &pw_buffer; video_process(&c);
    chunk.offset = 4; chunk.stride = 4;
    next_buffer = &pw_buffer; video_process(&c);
    chunk.stride = 12; chunk.size = 19;
    next_buffer = &pw_buffer; video_process(&c);
    assert(frames == 2 && returned == 4);
    atomic_store(&portal.active, false);
    c.last_pts = 0;
    repeat_static_frame(&c, 1);
    assert(frames == 2);
    tr_capture_stop(&c);
    assert(c.last_pixels == NULL);
    return 0;
}
