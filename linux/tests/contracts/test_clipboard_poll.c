#include "transfer/tr_transfer.h"

#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-server.h>

static void *serve(void *arg) {
    wl_display_run(arg);
    return NULL;
}

static bool receive(void *ctx, const uint8_t *frame, size_t len, uint64_t revision) {
    if (frame) {
        const uint8_t expected[] = {0x12, 0, 2, 0, 0, 0, 'o', 'k'};
        assert(revision == 1 && len == sizeof(expected) && !memcmp(frame, expected, len));
        atomic_fetch_add((atomic_int *)ctx, 1);
    }
    return true;
}

static void check_poll(const char *dir, const char *manager, const char *helper, bool enabled) {
    char path[512], log[512];
    snprintf(path, sizeof(path), "%s/wl-paste", dir);
    snprintf(log, sizeof(log), "%s/calls", dir);
    FILE *script = fopen(path, "w");
    assert(script);
    fprintf(script, "#!/bin/sh\n# %s\necho x >> \"$HOME/calls\"\n"
                    "if [ \"$1\" = --list-types ]; then echo text/plain; else printf ok; fi\n", helper);
    assert(fclose(script) == 0 && chmod(path, 0700) == 0);

    struct wl_display *display = wl_display_create();
    assert(display && wl_display_add_socket(display, "test-clipboard") == 0);
    struct wl_interface interface = {.name = manager, .version = 1};
    if (manager) assert(wl_global_create(display, &interface, 1, NULL, NULL));
    pthread_t thread;
    assert(pthread_create(&thread, NULL, serve, display) == 0);

    atomic_int frames = 0;
    tr_transfer_t *transfer = tr_transfer_create();
    assert(transfer);
    tr_transfer_monitor_clipboard(transfer, receive, &frames);
    for (int i = 0; i < (enabled ? 250 : 35) && atomic_load(&frames) < 2; i++)
        usleep(20000);
    if (enabled) {
        assert(atomic_load(&frames) >= 2);
    } else {
        assert(atomic_load(&frames) == 0 && access(log, F_OK) == -1);
        tr_transfer_clipboard_begin(transfer);
        tr_transfer_clipboard_suppress(transfer);
        assert(access(log, F_OK) == -1);
        char *text = tr_transfer_clipboard_get_text(transfer);
        assert(text && !strcmp(text, "ok"));
        free(text);
        if (manager) {
            script = fopen(path, "a");
            assert(script && fprintf(script, "# %s\n", manager) > 0 && fclose(script) == 0);
            tr_transfer_monitor_clipboard(transfer, receive, &frames);
            for (int i = 0; i < 250 && atomic_load(&frames) < 2; i++) usleep(20000);
            assert(atomic_load(&frames) >= 2);
        }
    }
    tr_transfer_destroy(transfer);
    wl_display_terminate(display);
    assert(pthread_join(thread, NULL) == 0);
    wl_display_destroy_clients(display);
    wl_display_destroy(display);
    struct stat st;
    assert(stat(log, &st) == 0 && (manager ? st.st_size >= 8 : st.st_size == 4));
    assert(unlink(log) == 0 && unlink(path) == 0);
}

void test_clipboard_poll(const char *dir) {
    assert(setenv("PATH", dir, 1) == 0);
    assert(setenv("XDG_RUNTIME_DIR", dir, 1) == 0);
    assert(setenv("WAYLAND_DISPLAY", "test-clipboard", 1) == 0);
    assert(unsetenv("WAYLAND_SOCKET") == 0);
    const char *wlr = "zwlr_data_control_manager_v1";
    const char *ext = "ext_data_control_manager_v1";
    check_poll(dir, NULL, wlr, false);
    check_poll(dir, ext, wlr, false);
    check_poll(dir, wlr, wlr, true);
    check_poll(dir, ext, ext, true);
}
