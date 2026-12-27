#include "host/tr_host_internal.h"
#include "input/tr_stylus_uinput.h"
#include "transfer_pacer.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

void tr_transfer_monitor_clipboard(tr_transfer_t *t, tr_clipboard_event_cb cb, void *ctx) {
    (void)t; (void)cb; (void)ctx;
}

static tr_display_t g_mock_displays[4];
static int g_mock_display_count = 0;

int tr_capture_list_displays_cached(tr_display_t *out, int max_out) {
    if (!out || max_out <= 0 || g_mock_display_count <= 0) return 0;
    int n = g_mock_display_count < max_out ? g_mock_display_count : max_out;
    memcpy(out, g_mock_displays, (size_t)n * sizeof(*out));
    return n;
}

static struct {
    int move_calls;
    double move_x;
    double move_y;
    int btn_calls;
    uint32_t last_btn;
    bool last_down;
    int down_count;
    int up_count;
} g_fb;

static void reset_fb(void) {
    memset(&g_fb, 0, sizeof(g_fb));
}

int tailrtc_send_datachannel_binary(tailrtc_t *rtc, const uint8_t *data, size_t len) { (void)rtc; (void)data; (void)len; return 0; }
int tailrtc_send_datachannel(tailrtc_t *rtc, const char *utf8, size_t len) { (void)rtc; (void)utf8; (void)len; return 0; }
void tailrtc_set_media_clock(tailrtc_t *rtc, uint64_t host_time_ns) { (void)rtc; (void)host_time_ns; }
tailrtc_t *tailrtc_create(const tailrtc_config_t *config) { (void)config; return NULL; }
void tailrtc_destroy(tailrtc_t *rtc) { (void)rtc; }
int tailrtc_send_video_frame_ex(tailrtc_t *rtc, const tailrtc_video_frame_t *frame) { (void)rtc; (void)frame; return 0; }
int tailrtc_send_audio_packet(tailrtc_t *rtc, const uint8_t *opus_data, size_t len, uint32_t rtp_ts_48khz) { (void)rtc; (void)opus_data; (void)len; (void)rtp_ts_48khz; return 0; }

void tr_input_mouse_move(tr_input_t *in, double norm_x, double norm_y) {
    (void)in;
    g_fb.move_calls++;
    g_fb.move_x = norm_x;
    g_fb.move_y = norm_y;
}

void tr_input_mouse_button(tr_input_t *in, uint32_t button_index, bool down) {
    (void)in;
    g_fb.btn_calls++;
    g_fb.last_btn = button_index;
    g_fb.last_down = down;
    if (down) g_fb.down_count++;
    else g_fb.up_count++;
}

void tr_input_mouse_wheel(tr_input_t *in, double dx, double dy) { (void)in; (void)dx; (void)dy; }
void tr_input_magnify(tr_input_t *in, tr_magnify_phase_t phase, bool has_pos, double norm_x, double norm_y, double amount) { (void)in; (void)phase; (void)has_pos; (void)norm_x; (void)norm_y; (void)amount; }
void tr_input_key(tr_input_t *in, const char *dom_code, bool down, uint8_t mods) { (void)in; (void)dom_code; (void)down; (void)mods; }
void tr_input_text(tr_input_t *in, const char *utf8_text) { (void)in; (void)utf8_text; }
void tr_input_release_all(tr_input_t *in) { (void)in; }
void tr_input_set_portal_session(tr_input_t *in, struct tr_portal_session *portal) { (void)in; (void)portal; }
void tr_input_destroy(tr_input_t *in) { (void)in; }

tr_capture_t *tr_capture_create(const char *display_id, int fps, tr_frame_cb cb, void *userdata) { (void)display_id; (void)fps; (void)cb; (void)userdata; return NULL; }
void tr_capture_set_hdr(tr_capture_t *cap, bool hdr) { (void)cap; (void)hdr; }
void tr_capture_set_show_cursor(tr_capture_t *cap, bool show_cursor) { (void)cap; (void)show_cursor; }
void tr_capture_stop(tr_capture_t *cap) { (void)cap; }
void tr_capture_destroy(tr_capture_t *cap) { (void)cap; }
void tr_capture_disable_dmabuf(tr_capture_t *cap) { (void)cap; }
int tr_capture_get_drm_render_idx(const tr_capture_t *cap) { (void)cap; return 0; }
void tr_capture_request_settle(tr_capture_t *cap) { (void)cap; }

tr_encoder_t *tr_encoder_create(const tr_encoder_cfg_t *cfg, tr_packet_cb cb, void *userdata) { (void)cfg; (void)cb; (void)userdata; return NULL; }
void tr_encoder_destroy(tr_encoder_t *enc) { (void)enc; }
int tr_encoder_encode(tr_encoder_t *enc, const tr_frame_t *frame, bool force_idr) { (void)enc; (void)frame; (void)force_idr; return 0; }
int tr_encoder_set_bitrate(tr_encoder_t *enc, uint32_t bitrate_bps) { (void)enc; (void)bitrate_bps; return 0; }
const char *tr_encoder_backend_name(const tr_encoder_t *enc) { (void)enc; return "sw_h264"; }
tr_codec_t tr_encoder_codec(const tr_encoder_t *enc) { (void)enc; return TR_CODEC_H264; }

tr_audio_t *tr_audio_create(tr_audio_pkt_cb cb, void *userdata) { (void)cb; (void)userdata; return NULL; }
int tr_audio_start(tr_audio_t *audio) { (void)audio; return 0; }
void tr_audio_stop(tr_audio_t *audio) { (void)audio; }
void tr_audio_destroy(tr_audio_t *audio) { (void)audio; }

uint64_t tr_host_now_ms(void) { return 0; }
void tr_host_refresh_idle_inhibit_locked(tr_host_t *host) { (void)host; }
void tr_host_sync_sleep_inhibit(tr_host_t *host) { (void)host; }

void tailhttp_pacer_session_started(void) {}
void tailhttp_pacer_session_ended(void) {}
void tailhttp_pacer_note_congestion(void) {}

static void write_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void make_pen(uint8_t out[20], uint8_t phase, bool barrel, bool eraser,
                     bool has_hover_tilt, bool has_roll, uint16_t x, uint16_t y,
                     uint16_t pressure, int16_t tilt_x, int16_t tilt_y,
                     uint16_t azimuth, uint16_t roll, uint32_t seq) {
    out[0] = 0x09u;
    out[1] = (uint8_t)((phase & 0x03u) |
                       (barrel ? 0x04u : 0u) |
                       (eraser ? 0x08u : 0u) |
                       (has_hover_tilt ? 0x10u : 0u) |
                       (has_roll ? 0x20u : 0u));
    write_le16(out + 2, x);
    write_le16(out + 4, y);
    write_le16(out + 6, pressure);
    write_le16(out + 8, (uint16_t)tilt_x);
    write_le16(out + 10, (uint16_t)tilt_y);
    write_le16(out + 12, azimuth);
    write_le16(out + 14, roll);
    write_le32(out + 16, seq);
}

static void make_mouse_move(uint8_t out[10], uint16_t x, uint16_t y, uint32_t seq) {
    memset(out, 0, 10);
    out[0] = 0x01u;
    write_le16(out + 2, x);
    write_le16(out + 4, y);
    write_le32(out + 6, seq);
}

static size_t drain_events(int rfd, struct input_event *evs, size_t max_evs) {
    size_t count = 0;
    while (count < max_evs) {
        ssize_t n = read(rfd, &evs[count], sizeof(evs[0]));
        if (n == (ssize_t)sizeof(evs[0])) {
            count++;
        } else {
            break;
        }
    }
    return count;
}

static bool has_ev(const struct input_event *evs, size_t n, uint16_t type, uint16_t code, int32_t value) {
    for (size_t i = 0; i < n; ++i) {
        if (evs[i].type == type && evs[i].code == code && evs[i].value == value) return true;
    }
    return false;
}

static bool find_ev_val(const struct input_event *evs, size_t n, uint16_t type, uint16_t code, int32_t *out_val) {
    for (size_t i = 0; i < n; ++i) {
        if (evs[i].type == type && evs[i].code == code) {
            *out_val = evs[i].value;
            return true;
        }
    }
    return false;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    uint8_t pkt[20];
    tr_stylus_frame_t f;

    make_pen(pkt, 1u, true, true, true, true, 0x1234u, 0xABCDu, 50000u, -4500, 6750, 18000u, 27050u, 0x01020304u);
    CHECK(tr_stylus_decode(pkt, sizeof(pkt), &f));
    CHECK(f.phase == 1u && f.barrel && f.eraser && f.has_hover_tilt && f.has_roll);
    CHECK(f.x == 0x1234u && f.y == 0xABCDu && f.pressure == 50000u);
    CHECK(f.tilt_x == -4500 && f.tilt_y == 6750 && f.azimuth == 18000u && f.roll == 27050u);
    CHECK(f.seq == 0x01020304u);
    CHECK(!tr_stylus_decode(NULL, 20u, &f));
    CHECK(!tr_stylus_decode(pkt, 19u, &f));
    CHECK(!tr_stylus_decode(pkt, 21u, &f));

    /* 1. Verify evdev event stream, sequence wraparound, inactivity proximity leave, and seq reset */
    int pfd[2];
    CHECK(pipe(pfd) == 0);
    CHECK(fcntl(pfd[0], F_SETFL, O_NONBLOCK) == 0);
    CHECK(fcntl(pfd[1], F_SETFL, O_NONBLOCK) == 0);

    tr_stylus_uinput_t st;
    tr_stylus_uinput_init_with_fd(&st, pfd[1]);
    tr_stylus_uinput_set_timeout_ns(&st, 40000000ULL);
    struct input_event evs[64];
    size_t n = 0;

    make_pen(pkt, 0u, false, false, false, false, 1000u, 2000u, 999u, 4500, -4500, 0u, 0u, 0xFFFFFFFFu);
    bool pen_up = false;
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    CHECK(!pen_up);
    n = drain_events(pfd[0], evs, 64);
    CHECK(n > 0);
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOOL_PEN, 1));
    CHECK(has_ev(evs, n, EV_ABS, ABS_X, 1000));
    CHECK(has_ev(evs, n, EV_ABS, ABS_Y, 2000));
    CHECK(has_ev(evs, n, EV_ABS, ABS_PRESSURE, 0));
    CHECK(has_ev(evs, n, EV_ABS, ABS_DISTANCE, 1));
    CHECK(has_ev(evs, n, EV_ABS, ABS_TILT_X, 0));
    CHECK(has_ev(evs, n, EV_ABS, ABS_TILT_Y, 0));
    CHECK(evs[n - 1].type == EV_SYN && evs[n - 1].code == SYN_REPORT);

    make_pen(pkt, 0u, false, false, false, false, 500u, 500u, 0u, 0, 0, 0u, 0u, 0xFFFFFFFEu);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    CHECK(drain_events(pfd[0], evs, 64) == 0);

    make_pen(pkt, 1u, true, false, true, false, 3000u, 4000u, 45000u, -15000, 15000, 0u, 0u, 1u);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    n = drain_events(pfd[0], evs, 64);
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOUCH, 1));
    CHECK(has_ev(evs, n, EV_KEY, BTN_STYLUS, 1));
    CHECK(has_ev(evs, n, EV_ABS, ABS_PRESSURE, 45000));
    CHECK(has_ev(evs, n, EV_ABS, ABS_DISTANCE, 0));
    CHECK(has_ev(evs, n, EV_ABS, ABS_TILT_X, -90));
    CHECK(has_ev(evs, n, EV_ABS, ABS_TILT_Y, 90));

    make_pen(pkt, 2u, true, false, false, false, 3500u, 4500u, 60000u, -3000, 4500, 0u, 0u, 3u);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    n = drain_events(pfd[0], evs, 64);
    CHECK(has_ev(evs, n, EV_ABS, ABS_PRESSURE, 60000));

    make_pen(pkt, 2u, true, false, false, false, 100u, 100u, 10000u, 0, 0, 0u, 0u, 2u);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    CHECK(drain_events(pfd[0], evs, 64) == 0);

    make_pen(pkt, 3u, false, false, false, false, 3500u, 4500u, 999u, 0, 0, 0u, 0u, 2u);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    CHECK(pen_up);
    n = drain_events(pfd[0], evs, 64);
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOUCH, 0));
    CHECK(has_ev(evs, n, EV_KEY, BTN_STYLUS, 0));
    CHECK(has_ev(evs, n, EV_ABS, ABS_PRESSURE, 0));

    usleep(120000);
    n = drain_events(pfd[0], evs, 64);
    CHECK(n > 0);
    CHECK(has_ev(evs, n, EV_ABS, ABS_DISTANCE, 1));
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOOL_PEN, 0));

    /* Disable timeout for deterministic multi-monitor & leaveProximity checks */
    tr_stylus_uinput_set_timeout_ns(&st, 0ULL);

    /* Multi-monitor coordinate mapping: DP-1 [0,0 1920x1080@1] + DP-2 [1920,0 3840x2160@2 -> 1920x1080 logical] */
    memset(g_mock_displays, 0, sizeof(g_mock_displays));
    snprintf(g_mock_displays[0].id, sizeof(g_mock_displays[0].id), "DP-1");
    g_mock_displays[0].x = 0;
    g_mock_displays[0].y = 0;
    g_mock_displays[0].width = 1920;
    g_mock_displays[0].height = 1080;
    g_mock_displays[0].scale = 1.0f;
    g_mock_displays[0].primary = true;
    snprintf(g_mock_displays[1].id, sizeof(g_mock_displays[1].id), "DP-2");
    g_mock_displays[1].x = 1920;
    g_mock_displays[1].y = 0;
    g_mock_displays[1].width = 3840;
    g_mock_displays[1].height = 2160;
    g_mock_displays[1].scale = 2.0f;
    g_mock_display_count = 2;

    tr_stylus_uinput_set_display(&st, "DP-2");
    make_pen(pkt, 1u, false, true, false, false, 32768u, 32768u, 32000u, 0, 0, 0u, 0u, 10u);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    n = drain_events(pfd[0], evs, 64);
    int32_t mapped_x = 0, mapped_y = 0;
    CHECK(find_ev_val(evs, n, EV_ABS, ABS_X, &mapped_x));
    CHECK(find_ev_val(evs, n, EV_ABS, ABS_Y, &mapped_y));
    CHECK(mapped_x > 49000 && mapped_x < 49300);
    CHECK(mapped_y > 32600 && mapped_y < 32900);
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOOL_RUBBER, 1));
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOUCH, 1));

    /* leave_proximity releases touch + rubber proximity while preserving seq=10 */
    CHECK(!tr_stylus_uinput_leave_proximity(&st, NULL, true));
    CHECK(drain_events(pfd[0], evs, 64) == 0);
    CHECK(tr_stylus_uinput_leave_proximity(&st, NULL, false));
    n = drain_events(pfd[0], evs, 64);
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOUCH, 0));
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOOL_RUBBER, 0));
    make_pen(pkt, 0u, false, false, false, false, 1000u, 1000u, 0u, 0, 0, 0u, 0u, 10u);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    CHECK(drain_events(pfd[0], evs, 64) == 0);

    /* Full release resets seq so seq=1 hover is accepted on next stroke/session */
    tr_stylus_uinput_release(&st, NULL);
    g_mock_display_count = 0;
    tr_stylus_uinput_set_display(&st, "DP-1");
    make_pen(pkt, 0u, false, false, false, false, 1000u, 1000u, 0u, 0, 0, 0u, 0u, 1u);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    n = drain_events(pfd[0], evs, 64);
    CHECK(has_ev(evs, n, EV_KEY, BTN_TOOL_PEN, 1));

    CHECK(tr_stylus_uinput_leave_proximity(&st, NULL, true));
    CHECK(has_ev(evs, drain_events(pfd[0], evs, 64), EV_KEY, BTN_TOOL_PEN, 0));

    /* Write failure resets FD without committing stale in_contact=true */
    close(pfd[0]);
    make_pen(pkt, 1u, false, false, false, false, 1000u, 1000u, 40000u, 0, 0, 0u, 0u, 2u);
    tr_stylus_uinput_handle(&st, pkt, sizeof(pkt), NULL, &pen_up);
    CHECK(!st.has_fd && !st.in_contact && !st.in_range);
    tr_stylus_uinput_destroy(&st, NULL);

    /* 2. Verify regular mouse leaves stylus proximity & non-writable /dev/uinput mouse fallback */
    tr_host_t host = {0};
    pthread_mutex_init(&host.mu, NULL);
    tr_session_t s;
    memset(&s, 0, sizeof(s));
    s.host = &host;
    pthread_mutex_init(&s.media_mu, NULL);
    int dummy_input = 1;
    s.input = (tr_input_t *)&dummy_input;
    tr_stylus_uinput_init(&s.stylus);
    s.stylus.disable_uinput = true;

    reset_fb();
    make_pen(pkt, 0u, false, false, false, false, 32768u, 16384u, 0u, 0, 0, 0u, 0u, 10u);
    tr_host_media_on_datachannel_message(&s, pkt, sizeof(pkt));
    CHECK(g_fb.move_calls == 1 && g_fb.btn_calls == 0);
    CHECK(fabs(g_fb.move_x - (32768.0 / 65535.0)) < 1e-6);

    make_pen(pkt, 1u, false, false, false, false, 32768u, 16384u, 40000u, 0, 0, 0u, 0u, 11u);
    tr_host_media_on_datachannel_message(&s, pkt, sizeof(pkt));
    CHECK(g_fb.move_calls == 2 && g_fb.down_count == 1 && g_fb.up_count == 0);

    uint8_t mm[10];
    make_mouse_move(mm, 16384u, 16384u, 1u);
    tr_host_media_on_datachannel_message(&s, mm, sizeof(mm));
    CHECK(g_fb.up_count == 0 && g_fb.move_calls == 2);
    make_pen(pkt, 3u, false, false, false, false, 32768u, 16384u, 0u, 0, 0, 0u, 0u, 12u);
    tr_host_media_on_datachannel_message(&s, pkt, sizeof(pkt));
    make_mouse_move(mm, 16384u, 16384u, 2u);
    tr_host_media_on_datachannel_message(&s, mm, sizeof(mm));
    CHECK(g_fb.up_count == 1 && g_fb.move_calls == 4);

    make_pen(pkt, 1u, false, false, false, false, 1000u, 1000u, 40000u, 0, 0, 0u, 0u, 14u);
    tr_host_media_on_datachannel_message(&s, pkt, sizeof(pkt));
    CHECK(g_fb.down_count == 2 && g_fb.up_count == 1);
    tr_stylus_uinput_close(&s.stylus, s.input);
    CHECK(g_fb.up_count == 2);
    tr_stylus_uinput_destroy(&s.stylus, s.input);

    /* 3. Live /dev/uinput eager open + injection + clean destroy when writable */
    if (tr_stylus_uinput_available()) {
        tr_stylus_uinput_t live;
        tr_stylus_uinput_init(&live);
        tr_stylus_uinput_open(&live);
        CHECK(live.has_fd && live.is_uinput_dev);
        make_pen(pkt, 0u, false, false, true, false, 16384u, 16384u, 0u, 1500, -1500, 0u, 0u, 1u);
        tr_stylus_uinput_handle(&live, pkt, sizeof(pkt), NULL, NULL);
        CHECK(live.in_range);
        make_pen(pkt, 1u, true, false, true, false, 16384u, 16384u, 32768u, 1500, -1500, 0u, 0u, 2u);
        tr_stylus_uinput_handle(&live, pkt, sizeof(pkt), NULL, NULL);
        CHECK(live.in_contact && live.barrel_down);
        tr_stylus_uinput_destroy(&live, NULL);
        CHECK(!live.has_fd && !live.in_contact && !live.in_range);
        puts("test_stylus_wire: live /dev/uinput check passed");
    }

    pthread_mutex_destroy(&s.media_mu);
    pthread_mutex_destroy(&host.mu);
    puts("test_stylus_wire: all checks passed");
    return 0;
}
