#include "media_clock.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

static void audio_clock_contract(void) {
    const int64_t anchor = 123456789;
    tr_media_audio_clock_t clock = {anchor, 0};
    for (uint64_t buffer = 0; buffer < 8100000ULL; buffer++) {
        int64_t pts = tr_media_audio_take(&clock, 512, 48000);
        CHECK(pts == anchor + (int64_t)(buffer * 32000ULL / 3ULL));
    }
    CHECK(tr_media_audio_take(&clock, 0, 48000) == anchor + 86400000000LL);

    clock = (tr_media_audio_clock_t){anchor + 90000000000LL, 0};
    uint64_t packet = 0;
    unsigned accumulated = 0;
    for (unsigned buffer = 0; buffer < 100001; buffer++) {
        unsigned left = 512;
        while (left) {
            unsigned take = left < 960 - accumulated ? left : 960 - accumulated;
            int64_t pts = tr_media_audio_take(&clock, take, 48000);
            if (!accumulated) CHECK(pts == anchor + 90000000000LL + (int64_t)(packet++ * 20000));
            accumulated = (accumulated + take) % 960;
            left -= take;
        }
    }
    printf("audio: 8100000 buffers, 24 hours, 0 us drift; 100001 split buffers passed\n");
}

static void audio_rtp_jitter_contract(void) {
    tr_media_audio_rtp_clock_t rtp = {0};
    const uint32_t base_ts = 0xFFFFFF00u; /* also exercises 32-bit wraparound */
    const int32_t jitter_ticks[] = {0, -240, 240, -180, 195, -5, 5, 120, -120, 40};
    uint32_t accum = 0;
    uint32_t prev_sent = 0;
    int packets = 0;

    /* 200 x 10 ms (480-sample) buffers with +/- 5 ms (+/- 240 ticks) QPC jitter */
    for (int i = 0; i < 200; i++) {
        uint32_t noisy_ts = base_ts + (uint32_t)(i * 480) +
            (uint32_t)jitter_ticks[i % (int)(sizeof(jitter_ticks) / sizeof(jitter_ticks[0]))];
        int reset = tr_media_audio_rtp_sync(&rtp, noisy_ts, 1, accum, 960, 0);
        CHECK(reset == (i == 0 ? 1 : 0));
        if (reset) accum = 0;
        accum += 480;
        if (accum == 960) {
            uint32_t sent = tr_media_audio_rtp_commit(&rtp, 960);
            if (packets > 0) CHECK((uint32_t)(sent - prev_sent) == 960u);
            prev_sent = sent;
            packets++;
            accum = 0;
        }
    }
    CHECK(packets == 100);

    /* Genuine >50 ms (+80 ms = +3840 ticks) jump re-anchors cleanly */
    uint32_t jump_ts = prev_sent + 960u + 3840u;
    CHECK(tr_media_audio_rtp_sync(&rtp, jump_ts, 1, 0, 960, 0) == 1);
    uint32_t after_jump = tr_media_audio_rtp_commit(&rtp, 960);
    CHECK(after_jump == jump_ts);

    /* Discontinuity with backward timestamp never snaps backward */
    uint32_t backward_ts = after_jump - 4800u;
    CHECK(tr_media_audio_rtp_sync(&rtp, backward_ts, 1, 0, 960, 1) == 1);
    /* Subsequent sub-frame 480-sample WASAPI buffers behind clock must NOT wipe accum */
    accum = 0;
    uint32_t neg_prev = after_jump;
    int neg_packets = 0;
    for (int i = 0; i < 10; i++) {
        uint32_t lagging_ts = backward_ts + (uint32_t)i * 480u;
        int reset = tr_media_audio_rtp_sync(&rtp, lagging_ts, 1, accum, 960, 0);
        CHECK(reset == 0);
        accum += 480u;
        if (accum == 960u) {
            uint32_t sent = tr_media_audio_rtp_commit(&rtp, 960);
            CHECK((int32_t)(sent - neg_prev) == 960);
            neg_prev = sent;
            neg_packets++;
            accum = 0;
        }
    }
    CHECK(neg_packets == 5);

    /* Microsecond audio clock (PipeWire): +/- 5 ms jitter keeps exact 20000 us / 960-tick steps */
    tr_media_audio_clock_t pw = {0};
    int anchored = 0;
    int64_t last_pts = 0;
    int has_sent = 0;
    const int64_t jitter_us[] = {0, -5000, 5000, -3200, 4100, -150, 150};
    for (int i = 0; i < 60; i++) {
        int64_t noisy_us = 10000000LL + (int64_t)i * 20000LL +
            jitter_us[i % (int)(sizeof(jitter_us) / sizeof(jitter_us[0]))];
        int reset = tr_media_audio_clock_sync(&pw, noisy_us, 1, last_pts, has_sent,
                                              48000, 960, &anchored, 0);
        CHECK(reset == (i == 0 ? 1 : 0));
        int64_t pts = tr_media_audio_take(&pw, 960, 48000);
        if (has_sent) {
            CHECK(pts - last_pts == 20000LL);
            uint32_t rtp_now = (uint32_t)(((uint64_t)pts * 48ULL) / 1000ULL);
            uint32_t rtp_prev = (uint32_t)(((uint64_t)last_pts * 48ULL) / 1000ULL);
            CHECK(rtp_now - rtp_prev == 960u);
        }
        last_pts = pts;
        has_sent = 1;
    }
    /* >50 ms forward jump re-anchors */
    CHECK(tr_media_audio_clock_sync(&pw, last_pts + 100000LL, 1, last_pts, has_sent,
                                    48000, 960, &anchored, 0) == 1);
    int64_t jump_pts = tr_media_audio_take(&pw, 960, 48000);
    CHECK(jump_pts == last_pts + 100000LL);
    last_pts = jump_pts;

    /* PipeWire backward discontinuity + 512-sample sub-frame negative drift must NOT blackout */
    int64_t pw_back_us = last_pts - 100000LL;
    CHECK(tr_media_audio_clock_sync(&pw, pw_back_us, 1, last_pts, has_sent,
                                    48000, 960, &anchored, 1) == 1);
    unsigned pw_accum = 0;
    int64_t pw_frame_pts = 0;
    int pw_neg_packets = 0;
    for (int buf = 0; buf < 16; buf++) {
        int64_t lagging_us = pw_back_us + (int64_t)((uint64_t)buf * 512ULL * 1000000ULL / 48000ULL);
        int reset = tr_media_audio_clock_sync(&pw, lagging_us, 1, last_pts, has_sent,
                                              48000, 960, &anchored, 0);
        CHECK(reset == 0);
        unsigned left = 512u;
        while (left > 0u) {
            unsigned take = left < 960u - pw_accum ? left : 960u - pw_accum;
            int64_t pts = tr_media_audio_take(&pw, take, 48000);
            if (pw_accum == 0u) pw_frame_pts = pts;
            pw_accum += take;
            left -= take;
            if (pw_accum == 960u) {
                CHECK(pw_frame_pts - last_pts == 20000LL);
                last_pts = pw_frame_pts;
                pw_neg_packets++;
                pw_accum = 0u;
            }
        }
    }
    CHECK(pw_neg_packets == 8);
    printf("audio_rtp_jitter: +/-5ms jitter -> exact +960 ticks, >50ms re-anchor, negative-drift safe passed\n");
}

static void video_clock_contract(void) {
    const uint64_t bases[] = {1000000ULL, 47721858000ULL, 95443717000ULL};
    const uint64_t offsets[] = {0, 250000, 100000, 100000, 250001, 266667};
    for (unsigned base = 0; base < sizeof(bases) / sizeof(bases[0]); base++) {
        uint64_t last = 0;
        uint32_t last_rtp = 0;
        for (unsigned frame = 0; frame < sizeof(offsets) / sizeof(offsets[0]); frame++) {
            uint64_t input = bases[base] + offsets[frame];
            uint64_t previous = last;
            uint64_t pts = tr_media_video_pts_us(&last, input);
            uint32_t rtp = (uint32_t)(pts * 9ULL / 100ULL);
            CHECK(pts >= input);
            if (frame) {
                CHECK(pts > previous);
                CHECK((int32_t)(rtp - last_rtp) > 0);
            } else {
                CHECK(pts == input);
            }
            last_rtp = rtp;
        }
        CHECK(last == bases[base] + offsets[5]);
    }
    printf("video: static repeat, delayed capture, equal timestamps and RTP wrap passed\n");
}

int main(void) {
    audio_clock_contract();
    audio_rtp_jitter_contract();
    video_clock_contract();
    return 0;
}
