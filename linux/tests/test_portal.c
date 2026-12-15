#include "tr_capture.h"
#include "tr_input.h"
#include "tr_desktop_portal.h"
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#define BUS "org.freedesktop.portal.Desktop"
#define PATH "/org/freedesktop/portal/desktop"
#define SESSION PATH "/session/test/tailremote"
#define RD "org.freedesktop.portal.RemoteDesktop"
#define SC "org.freedesktop.portal.ScreenCast"

static const char xml[] =
"<node><interface name='" RD "'>"
"<method name='CreateSession'><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>"
"<method name='SelectDevices'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>"
"<method name='Start'><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>"
"<method name='NotifyKeyboardKeycode'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='i' direction='in'/><arg type='u' direction='in'/></method>"
"<method name='NotifyPointerButton'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='i' direction='in'/><arg type='u' direction='in'/></method>"
"<method name='NotifyPointerMotionAbsolute'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='u' direction='in'/><arg type='d' direction='in'/><arg type='d' direction='in'/></method>"
"<method name='NotifyPointerAxis'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='d' direction='in'/><arg type='d' direction='in'/></method>"
"</interface><interface name='" SC "'>"
"<method name='SelectSources'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>"
"<method name='OpenPipeWireRemote'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='h' direction='out'/></method>"
"</interface><interface name='org.freedesktop.portal.Session'><method name='Close'/></interface>"
"<interface name='org.freedesktop.portal.Clipboard'>"
"<method name='RequestClipboard'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/></method>"
"<method name='SetSelection'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/></method>"
"<method name='SelectionRead'><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='h' direction='out'/></method>"
"<method name='SelectionWrite'><arg type='o' direction='in'/><arg type='u' direction='in'/><arg type='h' direction='out'/></method>"
"<method name='SelectionWriteDone'><arg type='o' direction='in'/><arg type='u' direction='in'/><arg type='b' direction='in'/></method>"
"</interface></node>";

static struct {
    GDBusConnection *bus;
    GMainContext *context;
    GMainLoop *loop;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool ready, deny, clipboard;
    int transfer_fd;
    bool transfer_done;
    unsigned calls, keys, buttons, moves, axes, closes;
    int last_key, last_button;
    unsigned last_state;
    double x, y;
} mock = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

static void method_call(GDBusConnection *bus, const char *sender, const char *path,
                        const char *iface, const char *method, GVariant *args,
                        GDBusMethodInvocation *invocation, void *data) {
    (void)path; (void)iface; (void)data;
    if (strcmp(iface, "org.freedesktop.portal.Clipboard") == 0) {
        if (strcmp(method, "SelectionRead") == 0 || strcmp(method, "SelectionWrite") == 0) {
            int fds[2];
            g_assert_cmpint(pipe(fds), ==, 0);
            bool reading = strcmp(method, "SelectionRead") == 0;
            if (reading) {
                g_assert_cmpint(write(fds[1], "Ubuntu clipboard", 16), ==, 16);
                close(fds[1]);
            } else mock.transfer_fd = fds[0];
            int fd = reading ? fds[0] : fds[1];
            GUnixFDList *list = g_unix_fd_list_new();
            int index = g_unix_fd_list_append(list, fd, NULL);
            g_dbus_method_invocation_return_value_with_unix_fd_list(invocation,
                g_variant_new("(h)", index), list);
            close(fd);
            g_object_unref(list);
        } else {
            if (strcmp(method, "SelectionWriteDone") == 0) {
                gboolean success;
                g_variant_get_child(args, 2, "b", &success);
                g_assert_true(success);
                char buf[32] = {0};
                g_assert_cmpint(read(mock.transfer_fd, buf, sizeof(buf) - 1), ==, 12);
                g_assert_cmpstr(buf, ==, "From browser");
                close(mock.transfer_fd);
                pthread_mutex_lock(&mock.mu);
                mock.transfer_done = true;
                pthread_cond_signal(&mock.cv);
                pthread_mutex_unlock(&mock.mu);
            }
            g_dbus_method_invocation_return_value(invocation, NULL);
        }
        return;
    }
    if (strcmp(method, "OpenPipeWireRemote") == 0) {
        g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.portal.Error.Failed", "No stream in mock");
        return;
    }
    if (strcmp(method, "Close") == 0) {
        pthread_mutex_lock(&mock.mu);
        ++mock.closes;
        pthread_mutex_unlock(&mock.mu);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_str_has_prefix(method, "Notify")) {
        pthread_mutex_lock(&mock.mu);
        ++mock.calls;
        if (strcmp(method, "NotifyKeyboardKeycode") == 0 || strcmp(method, "NotifyPointerButton") == 0) {
            int code; unsigned state;
            g_variant_get_child(args, 2, "i", &code);
            g_variant_get_child(args, 3, "u", &state);
            if (strcmp(method, "NotifyKeyboardKeycode") == 0) { ++mock.keys; mock.last_key = code; }
            else { ++mock.buttons; mock.last_button = code; }
            mock.last_state = state;
        } else if (strcmp(method, "NotifyPointerMotionAbsolute") == 0) {
            ++mock.moves;
            g_variant_get_child(args, 3, "d", &mock.x);
            g_variant_get_child(args, 4, "d", &mock.y);
        } else ++mock.axes;
        pthread_cond_signal(&mock.cv);
        pthread_mutex_unlock(&mock.mu);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    GVariant *opts = g_variant_get_child_value(args, g_variant_n_children(args) - 1);
    const char *token;
    g_assert_true(g_variant_lookup(opts, "handle_token", "&s", &token));
    char *sender_path = g_strdup(sender + 1);
    for (char *p = sender_path; *p; ++p) if (*p == '.') *p = '_';
    char *request = g_strdup_printf(PATH "/request/%s/%s", sender_path, token);
    GVariantBuilder result;
    g_variant_builder_init(&result, G_VARIANT_TYPE_VARDICT);
    if (strcmp(method, "CreateSession") == 0)
        g_variant_builder_add(&result, "{sv}", "session_handle", g_variant_new_string(SESSION));
    if (strcmp(method, "Start") == 0) {
        g_variant_builder_add(&result, "{sv}", "clipboard_enabled", g_variant_new_boolean(mock.clipboard));
        g_variant_builder_add(&result, "{sv}", "devices", g_variant_new_uint32(3));
        GVariantBuilder props, streams;
        g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&props, "{sv}", "size", g_variant_new("(ii)", 1920, 1080));
        g_variant_builder_init(&streams, G_VARIANT_TYPE("a(ua{sv})"));
        g_variant_builder_add(&streams, "(ua{sv})", 42u, &props);
        g_variant_builder_add(&result, "{sv}", "streams", g_variant_builder_end(&streams));
    }
    /* Deliberately emit before returning to exercise the subscription race. */
    g_dbus_connection_emit_signal(bus, sender, request, "org.freedesktop.portal.Request",
        "Response", g_variant_new("(ua{sv})", mock.deny && strcmp(method, "Start") == 0 ? 1u : 0u, &result), NULL);
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(o)", request));
    g_variant_unref(opts); g_free(request); g_free(sender_path);
}

static const GDBusInterfaceVTable vtable = { .method_call = method_call };
static void *mock_thread(void *address) {
    mock.context = g_main_context_new();
    g_main_context_push_thread_default(mock.context);
    mock.loop = g_main_loop_new(mock.context, FALSE);
    mock.bus = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, NULL);
    g_assert_nonnull(mock.bus);
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);
    for (unsigned i = 0; info->interfaces[i]; ++i)
        g_assert_cmpuint(g_dbus_connection_register_object(mock.bus, i == 2 ? SESSION : PATH,
            info->interfaces[i], &vtable, NULL, NULL, NULL), >, 0);
    GVariant *reply = g_dbus_connection_call_sync(mock.bus, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
        g_variant_new("(su)", BUS, 0u), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
    g_assert_nonnull(reply); g_variant_unref(reply);
    pthread_mutex_lock(&mock.mu);
    mock.ready = true; pthread_cond_signal(&mock.cv);
    pthread_mutex_unlock(&mock.mu);
    g_main_loop_run(mock.loop);
    g_dbus_node_info_unref(info);
    g_clear_object(&mock.bus);
    g_main_loop_unref(mock.loop);
    g_main_context_pop_thread_default(mock.context);
    g_main_context_unref(mock.context);
    return NULL;
}

static void wait_calls(unsigned count) {
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;
    pthread_mutex_lock(&mock.mu);
    while (mock.calls < count) g_assert_cmpint(pthread_cond_timedwait(&mock.cv, &mock.mu, &deadline), ==, 0);
    pthread_mutex_unlock(&mock.mu);
}
static void frame(const tr_frame_t *f, void *data) { (void)f; (void)data; }
static gboolean quit_mock(void *data) { (void)data; g_main_loop_quit(mock.loop); return G_SOURCE_REMOVE; }

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    GTestDBus *dbus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(dbus);
    pthread_t thread;
    pthread_create(&thread, NULL, mock_thread, (void *)g_test_dbus_get_bus_address(dbus));
    pthread_mutex_lock(&mock.mu);
    while (!mock.ready) pthread_cond_wait(&mock.cv, &mock.mu);
    pthread_mutex_unlock(&mock.mu);
    tr_display_t d;
    g_assert_cmpint(tr_capture_list_displays(&d, 1), ==, 0);
    g_assert_cmpint(tr_portal_init(), ==, 0);
    g_assert_cmpint(tr_capture_list_displays(&d, 1), ==, 1);
    g_assert_cmpstr(d.id, ==, "portal-42");
    g_assert_cmpint(d.width, ==, 1920);
    g_assert_cmpint(tr_portal_clipboard_available(), ==, 0); /* old Ubuntu portal */
    g_assert_null(tr_input_create_for_display("wrong"));
    g_assert_null(tr_capture_create("wrong", 60, frame, NULL, NULL));
    tr_capture_t *capture = tr_capture_create(d.id, 60, frame, NULL, NULL);
    g_assert_nonnull(capture);
    g_assert_cmpint(tr_capture_start(capture), ==, -1);
    tr_capture_destroy(capture);
    tr_input_t *input = tr_input_create();
    g_assert_nonnull(input);
    tr_input_mouse_move(input, 2.0, -1.0);
    tr_input_mouse_move(input, NAN, 0.5); /* no event */
    tr_input_mouse_button(input, 2, true);
    tr_input_mouse_button(input, 99, true); /* no event */
    tr_input_key(input, "KeyA", true, TR_MOD_CTRL);
    tr_input_mouse_wheel(input, 0, 120);
    tr_input_release_all(input);
    wait_calls(8); /* motion, button, Ctrl+A, axis, A/Ctrl/button releases */
    pthread_mutex_lock(&mock.mu);
    g_assert_cmpuint(mock.calls, ==, 8);
    g_assert_cmpuint(mock.moves, ==, 1);
    g_assert_cmpfloat(mock.x, ==, 1919);
    g_assert_cmpfloat(mock.y, ==, 0);
    g_assert_cmpuint(mock.keys, ==, 4);
    g_assert_cmpuint(mock.buttons, ==, 2);
    g_assert_cmpint(mock.last_button, ==, 0x111);
    g_assert_cmpint(mock.last_key, ==, 29);
    g_assert_cmpuint(mock.last_state, ==, 0);
    pthread_mutex_unlock(&mock.mu);
    g_dbus_connection_emit_signal(mock.bus, NULL, SESSION, "org.freedesktop.portal.Session", "Closed", NULL, NULL);
    for (int i = 0; i < 100 && tr_portal_is_active(); ++i) g_usleep(10000);
    g_assert_cmpint(tr_portal_is_active(), ==, 0);
    g_assert_cmpint(tr_capture_list_displays(&d, 1), ==, 0);
    tr_input_key(input, "KeyB", true, 0); /* revoked input is discarded */
    tr_input_destroy(input);
    tr_portal_shutdown();
    mock.deny = true;
    g_assert_cmpint(tr_portal_init(), ==, -1);
    tr_portal_shutdown();
    mock.deny = false;
    mock.clipboard = true;
    g_assert_cmpint(tr_portal_init(), ==, 0);
    g_assert_cmpint(tr_portal_clipboard_available(), ==, 1);
    char mime[64]; uint8_t *clip = NULL; size_t len = 0;
    g_assert_cmpint(tr_clipboard_read(mime, sizeof(mime), &clip, &len), ==, 0);
    g_assert_cmpstr(mime, ==, "text/plain;charset=utf-8");
    g_assert_cmpuint(len, ==, 16);
    g_assert_cmpstr((char *)clip, ==, "Ubuntu clipboard");
    free(clip);
    g_assert_cmpint(tr_clipboard_write("text/plain", (const uint8_t *)"From browser", 12), ==, 0);
    g_dbus_connection_emit_signal(mock.bus, NULL, PATH, "org.freedesktop.portal.Clipboard",
        "SelectionTransfer", g_variant_new("(osu)", SESSION, "text/plain", 1u), NULL);
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline); deadline.tv_sec += 5;
    pthread_mutex_lock(&mock.mu);
    while (!mock.transfer_done)
        g_assert_cmpint(pthread_cond_timedwait(&mock.cv, &mock.mu, &deadline), ==, 0);
    pthread_mutex_unlock(&mock.mu);
    g_assert_cmpint(tr_clipboard_write("text/plain", NULL, 1), ==, -1);
    g_assert_cmpint(tr_clipboard_write("text/plain", (const uint8_t *)"x", 16u * 1024u * 1024u + 1), ==, -1);
    tr_portal_shutdown();
    g_main_context_invoke(mock.context, quit_mock, NULL);
    pthread_join(thread, NULL);
    g_test_dbus_down(dbus);
    g_object_unref(dbus);
    return 0;
}
