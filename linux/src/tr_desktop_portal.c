/* GNOME/Ubuntu Wayland backend. All capture and injection is authorized through
 * one RemoteDesktop portal session; no compositor-private APIs or root input. */
#include "tr_capture.h"
#include "tr_input.h"
#include "tr_desktop_portal.h"
#include "tr_keymap.h"

#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PORTAL_BUS "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define RD_IFACE "org.freedesktop.portal.RemoteDesktop"
#define SC_IFACE "org.freedesktop.portal.ScreenCast"
#define CLIP_IFACE "org.freedesktop.portal.Clipboard"

static struct {
    GDBusConnection *bus;
    GMainContext *context;
    GMainLoop *loop;
    char *session;
    uint32_t node;
    int width, height;
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t ready_cv;
    bool ready, started;
    atomic_bool active;
    bool clipboard;
    char *clip_mime;
    uint8_t *clip_data;
    size_t clip_len;
} portal = { .lock = PTHREAD_MUTEX_INITIALIZER,
             .ready_cv = PTHREAD_COND_INITIALIZER };

static GVariant *empty_options(void) {
    return g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0);
}

typedef struct {
    GMainLoop *loop;
    GVariant *result;
    bool done;
} portal_request_t;

static void request_response(GDBusConnection *bus, const char *sender,
                             const char *path, const char *iface,
                             const char *signal, GVariant *args, void *data) {
    (void)bus; (void)sender; (void)path; (void)iface; (void)signal;
    portal_request_t *r = data;
    uint32_t response;
    GVariant *result;
    g_variant_get(args, "(u@a{sv})", &response, &result);
    if (response == 0) r->result = result;
    else g_variant_unref(result);
    r->done = true;
    g_main_loop_quit(r->loop);
}

static gboolean request_timeout(void *data) {
    portal_request_t *r = data;
    r->done = true;
    g_main_loop_quit(r->loop);
    return G_SOURCE_REMOVE;
}

/* Subscribe before calling: an immediate Response must not race subscription.
 * Predict the request path using a caller-provided unique handle_token. */
static GVariant *request(const char *iface, const char *method,
                         const char *token, GVariant *args) {
    const char *unique = g_dbus_connection_get_unique_name(portal.bus);
    char *sender = g_strdup(unique + 1);
    for (char *p = sender; *p; ++p) if (*p == '.') *p = '_';
    char *path = g_strdup_printf("/org/freedesktop/portal/desktop/request/%s/%s", sender, token);
    portal_request_t r = { .loop = g_main_loop_new(portal.context, FALSE) };
    guint subscription = g_dbus_connection_signal_subscribe(portal.bus,
        PORTAL_BUS, "org.freedesktop.portal.Request", "Response", path,
        NULL, G_DBUS_SIGNAL_FLAGS_NONE, request_response, &r, NULL);
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_sync(portal.bus, PORTAL_BUS,
        PORTAL_PATH, iface, method, args, G_VARIANT_TYPE("(o)"),
        G_DBUS_CALL_FLAGS_NONE, 10000, NULL, &error);
    if (reply) {
        GSource *timeout = g_timeout_source_new_seconds(120);
        g_source_set_callback(timeout, request_timeout, &r, NULL);
        g_source_attach(timeout, portal.context);
        if (!r.done) g_main_loop_run(r.loop);
        g_source_destroy(timeout);
        g_source_unref(timeout);
        if (!r.result) {
            g_dbus_connection_call(portal.bus, PORTAL_BUS, path,
                "org.freedesktop.portal.Request", "Close", NULL, NULL,
                G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
        }
        g_variant_unref(reply);
    } else {
        fprintf(stderr, "[portal] %s: %s\n", method, error ? error->message : "failed");
        g_clear_error(&error);
    }
    g_dbus_connection_signal_unsubscribe(portal.bus, subscription);
    g_main_loop_unref(r.loop);
    g_free(path);
    g_free(sender);
    return r.result;
}

static GVariantBuilder options(const char *token) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(token));
    return b;
}

static bool authorize(void) {
    GVariantBuilder b = options("tr_create");
    g_variant_builder_add(&b, "{sv}", "session_handle_token", g_variant_new_string("tailremote"));
    GVariant *result = request(RD_IFACE, "CreateSession", "tr_create", g_variant_new("(a{sv})", &b));
    if (!result) return false;
    const char *session = NULL;
    if (g_variant_lookup(result, "session_handle", "&s", &session) ||
        g_variant_lookup(result, "session_handle", "&o", &session))
        portal.session = g_strdup(session);
    g_variant_unref(result);
    if (!portal.session) return false;

    b = options("tr_devices");
    g_variant_builder_add(&b, "{sv}", "types", g_variant_new_uint32(3));
    result = request(RD_IFACE, "SelectDevices", "tr_devices",
        g_variant_new("(oa{sv})", portal.session, &b));
    if (!result) return false;
    g_variant_unref(result);

    b = options("tr_sources");
    g_variant_builder_add(&b, "{sv}", "types", g_variant_new_uint32(1));
    g_variant_builder_add(&b, "{sv}", "multiple", g_variant_new_boolean(FALSE));
    g_variant_builder_add(&b, "{sv}", "cursor_mode", g_variant_new_uint32(2));
    result = request(SC_IFACE, "SelectSources", "tr_sources",
        g_variant_new("(oa{sv})", portal.session, &b));
    if (!result) return false;
    g_variant_unref(result);

    /* Optional: older Ubuntu portal versions do not implement Clipboard. */
    GVariant *clip_reply = g_dbus_connection_call_sync(portal.bus, PORTAL_BUS,
        PORTAL_PATH, CLIP_IFACE, "RequestClipboard",
        g_variant_new("(o@a{sv})", portal.session, empty_options()), NULL,
        G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
    if (clip_reply) g_variant_unref(clip_reply);

    fprintf(stderr, "[portal] Allow screen sharing and remote control in the GNOME dialog.\n");
    b = options("tr_start");
    result = request(RD_IFACE, "Start", "tr_start",
        g_variant_new("(osa{sv})", portal.session, "", &b));
    if (!result) return false;
    uint32_t devices = 0;
    g_variant_lookup(result, "devices", "u", &devices);
    gboolean clipboard = FALSE;
    g_variant_lookup(result, "clipboard_enabled", "b", &clipboard);
    portal.clipboard = clipboard;
    GVariant *streams = g_variant_lookup_value(result, "streams", G_VARIANT_TYPE("a(ua{sv})"));
    bool ok = false;
    if (streams && g_variant_n_children(streams) == 1 && (devices & 3) == 3) {
        GVariant *entry = g_variant_get_child_value(streams, 0);
        GVariant *props;
        g_variant_get(entry, "(u@a{sv})", &portal.node, &props);
        g_variant_lookup(props, "size", "(ii)", &portal.width, &portal.height);
        /* New portal versions name the logical coordinate size explicitly. */
        g_variant_lookup(props, "logical_size", "(ii)", &portal.width, &portal.height);
        ok = portal.width > 0 && portal.height > 0;
        g_variant_unref(props);
        g_variant_unref(entry);
    }
    if (streams) g_variant_unref(streams);
    g_variant_unref(result);
    if (!ok) fprintf(stderr, "[portal] A monitor with size metadata and keyboard/pointer permission is required.\n");
    return ok;
}

static void session_closed(GDBusConnection *bus, const char *sender,
                           const char *path, const char *iface,
                           const char *signal, GVariant *args, void *data) {
    (void)bus; (void)sender; (void)path; (void)iface;
    (void)signal; (void)args; (void)data;
    atomic_store(&portal.active, false);
    fprintf(stderr, "[portal] Screen sharing was stopped. Restart the host to authorize a new session.\n");
}

static void clipboard_signal(GDBusConnection *bus, const char *sender,
                             const char *path, const char *iface,
                             const char *signal, GVariant *args, void *data);

static void *portal_thread(void *unused) {
    (void)unused;
    portal.context = g_main_context_new();
    g_main_context_push_thread_default(portal.context);
    portal.loop = g_main_loop_new(portal.context, FALSE);
    GError *error = NULL;
    portal.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    bool ok = portal.bus && authorize();
    if (error) {
        fprintf(stderr, "[portal] Session bus: %s\n", error->message);
        g_error_free(error);
    }
    guint closed_id = 0;
    if (ok) closed_id = g_dbus_connection_signal_subscribe(portal.bus,
        PORTAL_BUS, "org.freedesktop.portal.Session", "Closed", portal.session,
        NULL, G_DBUS_SIGNAL_FLAGS_NONE, session_closed, NULL, NULL);
    guint clip_id = 0;
    if (ok && portal.clipboard) clip_id = g_dbus_connection_signal_subscribe(portal.bus,
        PORTAL_BUS, CLIP_IFACE, NULL, PORTAL_PATH,
        NULL, G_DBUS_SIGNAL_FLAGS_NONE, clipboard_signal, NULL, NULL);
    pthread_mutex_lock(&portal.lock);
    atomic_store(&portal.active, ok);
    portal.ready = true;
    pthread_cond_signal(&portal.ready_cv);
    pthread_mutex_unlock(&portal.lock);
    if (ok) g_main_loop_run(portal.loop);
    atomic_store(&portal.active, false);
    if (closed_id) g_dbus_connection_signal_unsubscribe(portal.bus, closed_id);
    if (clip_id) g_dbus_connection_signal_unsubscribe(portal.bus, clip_id);
    if (portal.bus && portal.session) {
        GVariant *reply = g_dbus_connection_call_sync(portal.bus, PORTAL_BUS,
            portal.session, "org.freedesktop.portal.Session", "Close", NULL,
            NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
        if (reply) g_variant_unref(reply);
    }
    g_main_context_pop_thread_default(portal.context);
    /* Keep bus/session alive until all media/input users have been destroyed. */
    return NULL;
}

int tr_portal_init(void) {
    pthread_mutex_lock(&portal.lock);
    if (!portal.started) {
        portal.ready = false;
        if (pthread_create(&portal.thread, NULL, portal_thread, NULL) != 0) {
            pthread_mutex_unlock(&portal.lock);
            return -1;
        }
        portal.started = true;
    }
    while (!portal.ready) pthread_cond_wait(&portal.ready_cv, &portal.lock);
    bool ok = atomic_load(&portal.active);
    pthread_mutex_unlock(&portal.lock);
    return ok ? 0 : -1;
}

static gboolean quit_portal(void *unused) {
    (void)unused;
    g_main_loop_quit(portal.loop);
    return G_SOURCE_REMOVE;
}

void tr_portal_shutdown(void) {
    if (!portal.started) return;
    if (atomic_load(&portal.active))
        g_main_context_invoke(portal.context, quit_portal, NULL);
    /* If revoked, the event loop still needs to be stopped. */
    else if (portal.loop && g_main_loop_is_running(portal.loop))
        g_main_context_invoke(portal.context, quit_portal, NULL);
    pthread_join(portal.thread, NULL);
    g_clear_object(&portal.bus);
    g_clear_pointer(&portal.session, g_free);
    g_clear_pointer(&portal.clip_mime, g_free);
    g_clear_pointer(&portal.clip_data, g_free);
    portal.clipboard = false;
    g_main_loop_unref(portal.loop);
    g_main_context_unref(portal.context);
    portal.loop = NULL;
    portal.context = NULL;
    portal.started = false;
}

int tr_portal_is_active(void) { return atomic_load(&portal.active); }
int tr_portal_clipboard_available(void) { return tr_portal_is_active() && portal.clipboard; }

int tr_capture_list_displays(tr_display_t *out, int max_out) {
    if (!out || max_out <= 0) return -1;
    if (!tr_portal_is_active()) return 0;
    memset(out, 0, sizeof(*out));
    snprintf(out->id, sizeof(out->id), "portal-%u", portal.node);
    snprintf(out->name, sizeof(out->name), "GNOME shared monitor");
    out->width = portal.width;
    out->height = portal.height;
    out->refresh_hz = 60;
    out->scale = 1.0f;
    out->primary = true;
    return 1;
}

int tr_capture_ensure_headless(int w, int h, int fps, float scale, char *name, size_t cap) {
    (void)w; (void)h; (void)fps; (void)scale;
    if (name && cap) name[0] = '\0';
    return -1; /* Hyprland virtual outputs are not a GNOME capability. */
}
int tr_capture_remove_headless(const char *name) { (void)name; return -1; }

struct tr_capture {
    struct pw_thread_loop *loop;
    struct pw_context *context;
    struct pw_core *core;
    struct pw_stream *stream;
    struct spa_hook listener;
    struct spa_video_info_raw format;
    tr_frame_cb on_frame;
    void *userdata;
    int fps;
    int64_t last_pts;
    bool running;
    enum pw_stream_state state;
    struct spa_source *repeat_timer;
    uint8_t *last_pixels;
    size_t last_size;
    tr_frame_t last_frame;
};

static int64_t monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void video_format(void *data, uint32_t id, const struct spa_pod *param) {
    tr_capture_t *c = data;
    if (id == SPA_PARAM_Format && param)
        spa_format_video_raw_parse(param, &c->format);
}

static void video_state(void *data, enum pw_stream_state old,
                         enum pw_stream_state state, const char *error) {
    (void)old;
    tr_capture_t *c = data;
    c->state = state;
    if (state == PW_STREAM_STATE_ERROR)
        fprintf(stderr, "[portal] PipeWire: %s\n", error ? error : "stream failed");
    pw_thread_loop_signal(c->loop, false);
}

static void video_process(void *data) {
    tr_capture_t *c = data;
    struct pw_buffer *b = pw_stream_dequeue_buffer(c->stream);
    if (!b) return;
    struct spa_buffer *buf = b->buffer;
    int64_t now = monotonic_us();
    if (tr_portal_is_active() &&
        buf && buf->n_datas > 0 && c->format.size.width && c->format.size.height) {
        struct spa_data *d = &buf->datas[0];
        uint32_t w = c->format.size.width, h = c->format.size.height;
        if (d->data && d->chunk && d->chunk->stride > 0 &&
            w <= UINT32_MAX / 4 && (uint32_t)d->chunk->stride >= w * 4 &&
            d->chunk->offset <= d->maxsize && d->chunk->size <= d->maxsize - d->chunk->offset &&
            (uint64_t)(h - 1) * (uint32_t)d->chunk->stride + (uint64_t)w * 4 <= d->chunk->size) {
            tr_frame_t f = { .width = w, .height = h,
                .stride = (uint32_t)d->chunk->stride,
                .drm_format = (c->format.format == SPA_VIDEO_FORMAT_BGRx ||
                               c->format.format == SPA_VIDEO_FORMAT_BGRA) ?
                               0x34325258u : 0x34324258u,
                .dmabuf_fd = -1, .shm_data = (uint8_t *)d->data + d->chunk->offset,
                .shm_size = d->chunk->size, .pts_us = now };
            c->last_pts = now;
            c->on_frame(&f, c->userdata);
            /* Keep a packed copy: PipeWire can stop producing on a static
             * desktop, including before WebRTC has finished connecting. */
            size_t packed_size = (size_t)w * h * 4u;
            if (packed_size != c->last_size) {
                free(c->last_pixels);
                c->last_pixels = packed_size <= 256u * 1024u * 1024u ? malloc(packed_size) : NULL;
                c->last_size = c->last_pixels ? packed_size : 0;
            }
            if (c->last_pixels) {
                for (uint32_t row = 0; row < h; ++row)
                    memcpy(c->last_pixels + (size_t)row * w * 4u,
                           f.shm_data + (size_t)row * f.stride, (size_t)w * 4u);
                c->last_frame = f;
                c->last_frame.stride = w * 4u;
                c->last_frame.shm_data = c->last_pixels;
                c->last_frame.shm_size = packed_size;
            }
        }
    }
    pw_stream_queue_buffer(c->stream, b);
}

static void repeat_static_frame(void *data, uint64_t expirations) {
    (void)expirations;
    tr_capture_t *c = data;
    int64_t now = monotonic_us();
    if (tr_portal_is_active() && c->last_pixels && now - c->last_pts >= 100000) {
        c->last_frame.pts_us = now;
        c->last_frame.is_settle = true;
        c->on_frame(&c->last_frame, c->userdata);
        c->last_pts = now;
    }
}

static const struct pw_stream_events video_events = {
    PW_VERSION_STREAM_EVENTS, .state_changed = video_state,
    .param_changed = video_format, .process = video_process,
};
static pthread_once_t pw_once = PTHREAD_ONCE_INIT;
static void init_pw(void) { pw_init(NULL, NULL); }

tr_capture_t *tr_capture_create(const char *display_id, int fps, tr_frame_cb frame,
                                tr_cursor_cb cursor, void *data) {
    (void)cursor;
    tr_display_t d;
    if (!frame || tr_capture_list_displays(&d, 1) != 1 ||
        (display_id && *display_id && strcmp(display_id, d.id) != 0)) return NULL;
    tr_capture_t *c = calloc(1, sizeof(*c));
    if (c) { c->on_frame = frame; c->userdata = data; c->fps = fps > 0 && fps <= 120 ? fps : 60; }
    return c;
}

int tr_capture_start(tr_capture_t *c) {
    if (!c || !tr_portal_is_active()) return -1;
    if (c->running) return 0;
    pthread_once(&pw_once, init_pw);
    GUnixFDList *fds = NULL;
    GVariant *reply = g_dbus_connection_call_with_unix_fd_list_sync(portal.bus,
        PORTAL_BUS, PORTAL_PATH, SC_IFACE, "OpenPipeWireRemote",
        g_variant_new("(o@a{sv})", portal.session, empty_options()),
        G_VARIANT_TYPE("(h)"), G_DBUS_CALL_FLAGS_NONE, 10000, NULL, &fds, NULL, NULL);
    if (!reply) return -1;
    int index;
    g_variant_get(reply, "(h)", &index);
    int fd = fds ? g_unix_fd_list_get(fds, index, NULL) : -1;
    g_clear_object(&fds);
    g_variant_unref(reply);
    if (fd < 0) return -1;
    c->loop = pw_thread_loop_new("tailremote-screen", NULL);
    if (!c->loop) { close(fd); return -1; }
    c->context = pw_context_new(pw_thread_loop_get_loop(c->loop), NULL, 0);
    if (!c->context) { close(fd); goto fail; }
    c->core = pw_context_connect_fd(c->context, fd, NULL, 0); /* consumes fd */
    if (!c->core) goto fail;
    c->stream = pw_stream_new(c->core, "TailRemote screen",
        pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY,
                          "Capture", PW_KEY_MEDIA_ROLE, "Screen", NULL));
    if (!c->stream) goto fail;
    pw_stream_add_listener(c->stream, &c->listener, &video_events, c);
    c->repeat_timer = pw_loop_add_timer(pw_thread_loop_get_loop(c->loop), repeat_static_frame, c);
    if (!c->repeat_timer) goto fail;
    struct timespec interval = { .tv_sec = 0, .tv_nsec = 100000000 };
    pw_loop_update_timer(pw_thread_loop_get_loop(c->loop), c->repeat_timer,
                         &interval, &interval, false);
    uint8_t storage[1024];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage, sizeof(storage));
    const struct spa_pod *params[] = {
        spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
            SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
            SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
            SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(4, SPA_VIDEO_FORMAT_BGRx,
                SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA),
            SPA_FORMAT_VIDEO_maxFramerate, SPA_POD_Fraction(&SPA_FRACTION(c->fps, 1)))
    };
    if (pw_stream_connect(c->stream, PW_DIRECTION_INPUT, portal.node,
        PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS, params, 1) < 0) goto fail;
    pw_thread_loop_lock(c->loop);
    if (pw_thread_loop_start(c->loop) < 0) {
        pw_thread_loop_unlock(c->loop);
        goto fail;
    }
    c->running = true;
    while (c->state != PW_STREAM_STATE_PAUSED && c->state != PW_STREAM_STATE_STREAMING &&
           c->state != PW_STREAM_STATE_ERROR) {
        if (pw_thread_loop_timed_wait(c->loop, 10) < 0) break;
    }
    bool ready = c->state == PW_STREAM_STATE_PAUSED || c->state == PW_STREAM_STATE_STREAMING;
    pw_thread_loop_unlock(c->loop);
    if (!ready) goto fail;
    return 0;
fail:
    tr_capture_stop(c);
    return -1;
}

void tr_capture_stop(tr_capture_t *c) {
    if (!c) return;
    if (c->running) pw_thread_loop_stop(c->loop);
    c->running = false;
    if (c->repeat_timer) {
        pw_loop_destroy_source(pw_thread_loop_get_loop(c->loop), c->repeat_timer);
        c->repeat_timer = NULL;
    }
    if (c->stream) { pw_stream_destroy(c->stream); c->stream = NULL; }
    if (c->core) { pw_core_disconnect(c->core); c->core = NULL; }
    if (c->context) { pw_context_destroy(c->context); c->context = NULL; }
    if (c->loop) { pw_thread_loop_destroy(c->loop); c->loop = NULL; }
    free(c->last_pixels);
    c->last_pixels = NULL;
    c->last_size = 0;
}
void tr_capture_destroy(tr_capture_t *c) { if (c) { tr_capture_stop(c); free(c); } }
void tr_capture_set_show_cursor(tr_capture_t *c, bool show) { (void)c; (void)show; }
void tr_capture_disable_dmabuf(tr_capture_t *c) { (void)c; }
void tr_capture_request_settle(tr_capture_t *c) { (void)c; }

struct tr_input {
    pthread_mutex_t lock;
    bool keys[256];
    bool buttons[5];
    bool hinted[4];
    uint32_t inhibit_cookie;
};

static void notify(const char *method, GVariant *args) {
    /* Consume the floating argument even if the user revoked sharing. */
    g_variant_ref_sink(args);
    if (tr_portal_is_active()) g_dbus_connection_call(portal.bus, PORTAL_BUS,
        PORTAL_PATH, RD_IFACE, method, args, NULL, G_DBUS_CALL_FLAGS_NONE,
        5000, NULL, NULL, NULL);
    g_variant_unref(args);
}

tr_input_t *tr_input_create_for_display(const char *id) {
    tr_display_t d;
    if (tr_capture_list_displays(&d, 1) != 1 || (id && *id && strcmp(id, d.id))) return NULL;
    tr_input_t *in = calloc(1, sizeof(*in));
    if (in && pthread_mutex_init(&in->lock, NULL) != 0) { free(in); return NULL; }
    return in;
}
tr_input_t *tr_input_create(void) { return tr_input_create_for_display(NULL); }
void tr_input_set_output(tr_input_t *in, const char *id) { (void)in; (void)id; }

void tr_input_mouse_move(tr_input_t *in, double x, double y) {
    if (!in || !isfinite(x) || !isfinite(y) || !tr_portal_is_active()) return;
    x = fmax(0, fmin(1, x)) * (portal.width - 1);
    y = fmax(0, fmin(1, y)) * (portal.height - 1);
    notify("NotifyPointerMotionAbsolute", g_variant_new("(o@a{sv}udd)",
        portal.session, empty_options(), portal.node, x, y));
}
static const int buttons[5] = { 0x110, 0x112, 0x111, 0x113, 0x114 };
static void button_event(uint32_t button, bool down) {
    notify("NotifyPointerButton", g_variant_new("(o@a{sv}iu)",
        portal.session, empty_options(), buttons[button], down ? 1u : 0u));
}
void tr_input_mouse_button(tr_input_t *in, uint32_t button, bool down) {
    if (!in || button >= 5) return;
    pthread_mutex_lock(&in->lock);
    in->buttons[button] = down;
    button_event(button, down);
    pthread_mutex_unlock(&in->lock);
}
void tr_input_mouse_wheel(tr_input_t *in, double dx, double dy) {
    if (!in || !isfinite(dx) || !isfinite(dy)) return;
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "finish", g_variant_new_boolean(TRUE));
    notify("NotifyPointerAxis", g_variant_new("(oa{sv}dd)", portal.session, &b, dx, dy));
}
static void key_event(uint32_t code, bool down) {
    notify("NotifyKeyboardKeycode", g_variant_new("(o@a{sv}iu)",
        portal.session, empty_options(), (int32_t)code, down ? 1u : 0u));
}
void tr_input_key(tr_input_t *in, const char *code, bool down, uint8_t mods) {
    uint32_t key = dom_code_to_evdev(code);
    if (!in || key == 0 || key >= 256) return;
    pthread_mutex_lock(&in->lock);
    const uint32_t modifiers[4] = {42, 29, 56, 125};
    bool modifier = key == 42 || key == 54 || key == 29 || key == 97 ||
                    key == 56 || key == 100 || key == 125 || key == 126;
    if (!modifier) for (uint32_t i = 0; i < 4; ++i) {
        bool hint = (mods & (1u << i)) != 0 && !in->keys[modifiers[i]];
        if (hint != in->hinted[i]) {
            key_event(modifiers[i], hint);
            in->hinted[i] = hint;
        }
    }
    in->keys[key] = down;
    key_event(key, down);
    pthread_mutex_unlock(&in->lock);
}
void tr_input_release_all(tr_input_t *in) {
    if (!in) return;
    pthread_mutex_lock(&in->lock);
    for (uint32_t i = 0; i < 256; ++i) if (in->keys[i]) { key_event(i, false); in->keys[i] = false; }
    for (uint32_t i = 0; i < 5; ++i) if (in->buttons[i]) { button_event(i, false); in->buttons[i] = false; }
    const uint32_t modifiers[4] = {42, 29, 56, 125};
    for (uint32_t i = 0; i < 4; ++i) if (in->hinted[i]) { key_event(modifiers[i], false); in->hinted[i] = false; }
    pthread_mutex_unlock(&in->lock);
}
void tr_input_destroy(tr_input_t *in) {
    if (in) { tr_input_set_idle_inhibit(in, false); tr_input_release_all(in); pthread_mutex_destroy(&in->lock); free(in); }
}
void tr_input_set_idle_inhibit(tr_input_t *in, bool active) {
    if (!in || !portal.bus) return;
    pthread_mutex_lock(&in->lock);
    if (active && !in->inhibit_cookie) {
        GVariant *reply = g_dbus_connection_call_sync(portal.bus,
            "org.gnome.SessionManager", "/org/gnome/SessionManager",
            "org.gnome.SessionManager", "Inhibit",
            g_variant_new("(susu)", "tailremote", 0u, "Remote desktop viewer connected", 8u),
            G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL);
        if (reply) { g_variant_get(reply, "(u)", &in->inhibit_cookie); g_variant_unref(reply); }
    } else if (!active && in->inhibit_cookie) {
        g_dbus_connection_call(portal.bus, "org.gnome.SessionManager",
            "/org/gnome/SessionManager", "org.gnome.SessionManager", "Uninhibit",
            g_variant_new("(u)", in->inhibit_cookie), NULL,
            G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
        in->inhibit_cookie = 0;
    }
    pthread_mutex_unlock(&in->lock);
}

/* Clipboard portal transfers are bounded and use nonblocking FDs so a stalled
 * application cannot indefinitely block the host or its portal event loop. */
#define CLIP_MAX (16u * 1024u * 1024u)
static int selection_fd(const char *method, GVariant *args) {
    GUnixFDList *fds = NULL;
    GVariant *reply = g_dbus_connection_call_with_unix_fd_list_sync(portal.bus,
        PORTAL_BUS, PORTAL_PATH, CLIP_IFACE, method, args,
        G_VARIANT_TYPE("(h)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &fds, NULL, NULL);
    if (!reply) return -1;
    int index;
    g_variant_get(reply, "(h)", &index);
    int fd = fds ? g_unix_fd_list_get(fds, index, NULL) : -1;
    g_clear_object(&fds);
    g_variant_unref(reply);
    if (fd >= 0) {
        int flags = fcntl(fd, F_GETFL);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) { close(fd); return -1; }
    }
    return fd;
}

static bool wait_fd(int fd, short events, int64_t deadline) {
    int64_t left = deadline - monotonic_us();
    if (left <= 0) return false;
    struct pollfd p = { .fd = fd, .events = events };
    int rc;
    do { rc = poll(&p, 1, (int)(left / 1000 + 1)); } while (rc < 0 && errno == EINTR);
    return rc > 0 && (p.revents & (events | POLLHUP));
}

static void clipboard_signal(GDBusConnection *bus, const char *sender,
                             const char *path, const char *iface,
                             const char *signal, GVariant *args, void *data) {
    (void)bus; (void)sender; (void)path; (void)iface; (void)data;
    if (strcmp(signal, "SelectionOwnerChanged") == 0) {
        const char *session;
        GVariant *opts;
        g_variant_get(args, "(&o@a{sv})", &session, &opts);
        gboolean ours = FALSE;
        g_variant_lookup(opts, "session_is_owner", "b", &ours);
        if (!ours && strcmp(session, portal.session) == 0) {
            pthread_mutex_lock(&portal.lock);
            g_clear_pointer(&portal.clip_data, g_free);
            g_clear_pointer(&portal.clip_mime, g_free);
            portal.clip_len = 0;
            pthread_mutex_unlock(&portal.lock);
        }
        g_variant_unref(opts);
    } else if (strcmp(signal, "SelectionTransfer") == 0) {
        const char *session, *mime;
        uint32_t serial;
        g_variant_get(args, "(&o&su)", &session, &mime, &serial);
        if (strcmp(session, portal.session) != 0) return;
        pthread_mutex_lock(&portal.lock);
        bool ok = portal.clip_mime && strcmp(mime, portal.clip_mime) == 0;
        size_t len = portal.clip_len;
        uint8_t *copy = ok ? g_memdup2(portal.clip_data, len) : NULL;
        pthread_mutex_unlock(&portal.lock);
        int fd = ok ? selection_fd("SelectionWrite", g_variant_new("(ou)", session, serial)) : -1;
        ok = fd >= 0;
        size_t pos = 0;
        int64_t deadline = monotonic_us() + 1500000;
        while (ok && pos < len) {
            if (!wait_fd(fd, POLLOUT, deadline)) { ok = false; break; }
            ssize_t n = write(fd, copy + pos, len - pos);
            if (n > 0) pos += (size_t)n;
            else if (n < 0 && errno != EINTR && errno != EAGAIN) ok = false;
        }
        if (fd >= 0) close(fd);
        g_free(copy);
        g_dbus_connection_call(portal.bus, PORTAL_BUS, PORTAL_PATH, CLIP_IFACE,
            "SelectionWriteDone", g_variant_new("(oub)", session, serial, ok),
            NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
    }
}

int tr_clipboard_write(const char *mime, const uint8_t *data, size_t len) {
    if (!tr_portal_clipboard_available() || !mime || !*mime || (!data && len) || len > CLIP_MAX) return -1;
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    const char *types[] = { mime, NULL };
    g_variant_builder_add(&b, "{sv}", "mime_types", g_variant_new_strv(types, -1));
    pthread_mutex_lock(&portal.lock);
    g_free(portal.clip_data);
    g_free(portal.clip_mime);
    portal.clip_data = g_memdup2(data, len);
    portal.clip_mime = g_strdup(mime);
    portal.clip_len = len;
    pthread_mutex_unlock(&portal.lock);
    GVariant *reply = g_dbus_connection_call_sync(portal.bus, PORTAL_BUS,
        PORTAL_PATH, CLIP_IFACE, "SetSelection", g_variant_new("(oa{sv})", portal.session, &b),
        NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
    if (!reply) return -1;
    g_variant_unref(reply);
    return 0;
}

int tr_clipboard_read(char *mime, size_t cap, uint8_t **out, size_t *len) {
    if (!mime || cap == 0 || !out || !len) return -1;
    *out = NULL; *len = 0; mime[0] = '\0';
    if (!tr_portal_clipboard_available()) return -1;
    const char *types[] = { "text/plain;charset=utf-8", "text/plain", "text/html", "text/uri-list" };
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
        int fd = selection_fd("SelectionRead", g_variant_new("(os)", portal.session, types[i]));
        if (fd < 0) continue;
        uint8_t *buf = malloc(CLIP_MAX + 1u);
        if (!buf) { close(fd); return -1; }
        size_t size = 0;
        bool ok = false;
        int64_t deadline = monotonic_us() + 1500000;
        while (size <= CLIP_MAX && wait_fd(fd, POLLIN, deadline)) {
            ssize_t n = read(fd, buf + size, CLIP_MAX + 1u - size);
            if (n == 0) { ok = true; break; }
            if (n > 0) size += (size_t)n;
            else if (errno != EINTR && errno != EAGAIN) break;
        }
        close(fd);
        if (ok && size <= CLIP_MAX) {
            buf[size] = 0;
            snprintf(mime, cap, "%s", types[i]);
            *out = buf; *len = size;
            return 0;
        }
        free(buf);
    }
    return -1;
}
