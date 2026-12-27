#include "tailrtc_internal.h"
#include "test_common.h"

#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <time.h>
#endif

typedef struct {
    uint8_t packet[128];
    unsigned expected_max;
    int count;
} playout_packet_t;

static uint8_t *acquire_packet(void *ctx, size_t *cap)
{
    playout_packet_t *packet = ctx;
    *cap = sizeof(packet->packet);
    return packet->packet;
}

static int check_packet(void *ctx, size_t len)
{
    playout_packet_t *packet = ctx;
    const uint8_t *p = packet->packet;
    CHECK(len >= 21u && p[0] == 0x90u);
    CHECK(tailrtc_rd_be16(p + 12) == 0xBEDEu);
    CHECK(p[16] == 0x52u && p[17] == 0u);
    CHECK((((unsigned)p[18] & 15u) << 8 | p[19]) == packet->expected_max);
    packet->count++;
    return 0;
}

static void check_playout(tailrtc_t *rtc, unsigned max_10ms)
{
    playout_packet_t packet = {.expected_max = max_10ms};
    const uint8_t frame[] = {0, 0, 0, 1, 0x41, 0x80};
    CHECK(tailrtc_h264_packetize_frame(&rtc->rtp_sender, frame, sizeof(frame),
          0, 90000u, 0, NULL, 0, NULL, 0, acquire_packet, check_packet, &packet) == 1);
    CHECK(packet.count == 1);
}

static void test_clean_lan_post_idr_pacer_debt_bound(void)
{
    tailrtc_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    tailrtc_t *rtc = tailrtc_create(&cfg);
    CHECK(rtc != NULL);

    tailrtc_srtp_keys_t keys;
    memset(&keys, 0x33, sizeof(keys));
    keys.profile = TAILRTC_SRTP_AES128_CM_HMAC_SHA1_80;
    keys.local_key_len = 30u;
    keys.remote_key_len = 30u;
    tailrtc_srtp_t *srtp = tailrtc_srtp_create(&keys);
    CHECK(srtp != NULL);

    struct sockaddr_storage norm;
    socklen_t norm_len = 0;
    struct sockaddr_in dst4;
    memset(&dst4, 0, sizeof(dst4));
    dst4.sin_family = AF_INET;
    dst4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst4.sin_port = htons(tailrtc_local_port(rtc));
    struct sockaddr_storage raw;
    memset(&raw, 0, sizeof(raw));
    memcpy(&raw, &dst4, sizeof(dst4));
    CHECK(tailrtc_normalize_peer_addr(rtc, &raw, &norm, &norm_len) == 0);

    rtc->remote_addr = norm;
    rtc->remote_addr_len = norm_len;
    rtc->has_remote_addr = 1;
    rtc->io_rtt_ms = 2.0;
    rtc->bwe.min_rtt_ms = 2.0;
    rtc->bwe.target_bps = 4000000u;
    atomic_store(&rtc->srtp, srtp);
    atomic_store(&rtc->connected, 1);
    atomic_store(&rtc->video_enabled, 1);
    tailrtc_rtp_sender_init(&rtc->rtp_sender, 0x11223344u, 96u, 1180u);

    const size_t idr_len = 560000u;
    uint8_t *idr = (uint8_t *)calloc(1, 4u + idr_len);
    CHECK(idr != NULL);
    idr[3] = 1u;
    idr[4] = 0x65u;
    tailrtc_video_frame_t vf;
    memset(&vf, 0, sizeof(vf));
    vf.codec = TAILRTC_CODEC_H264;
    vf.data = idr;
    vf.len = 4u + idr_len;
    vf.rtp_timestamp_90khz = 90000u;
    vf.is_keyframe = 1;

    CHECK(tailrtc_send_video_frame_ex(rtc, &vf) > 450);
    CHECK(tailrtc_drain_tx_slab(rtc) == 0);
    CHECK(tailrtc_slab_used(&rtc->tx_slab) == 0u);
    CHECK(rtc->pacer_tokens_bytes >= -32768.0);

    uint8_t sink[2048];
    while (tailrtc_recvfrom(rtc->sock, sink, sizeof(sink), 0, NULL, NULL) > 0) {}

    rtc->pacer_last_us -= 5000ULL;
    const size_t p_len = 16000u;
    idr[4] = 0x41u;
    vf.len = 4u + p_len;
    vf.rtp_timestamp_90khz = 91500u;
    vf.is_keyframe = 0;
    CHECK(tailrtc_send_video_frame_ex(rtc, &vf) > 10);
    CHECK(tailrtc_drain_tx_slab(rtc) == 0);
    CHECK(tailrtc_slab_used(&rtc->tx_slab) == 0u);
    CHECK(rtc->pacer_next_wait_us == 0ULL);

    atomic_store(&rtc->audio_enabled, 1);
    rtc->last_audio_send_us = tailrtc_now_us();
    rtc->bwe.burst_delivery_bps = 150000000.0;
    idr[4] = 0x65u;
    vf.len = 4u + idr_len;
    vf.rtp_timestamp_90khz = 93000u;
    vf.is_keyframe = 1;
    CHECK(tailrtc_send_video_frame_ex(rtc, &vf) > 450);
    do {
        rtc->pacer_last_us -= 50000ULL;
        uint64_t before = rtc->bytes_sent;
        int result = tailrtc_drain_tx_slab(rtc);
        uint64_t burst = rtc->bytes_sent - before;
        CHECK(burst > 0 && burst <= 16384u);
        while (tailrtc_recvfrom(rtc->sock, sink, sizeof(sink), 0, NULL, NULL) > 0) {}
        if (result == 0) break;
        CHECK(result == 3);
    } while (1);
    CHECK(tailrtc_slab_used(&rtc->tx_slab) == 0u);

    free(idr);
    tailrtc_destroy(rtc);
}

void test_media_clock_contract(void)
{
    test_clean_lan_post_idr_pacer_debt_bound();

    tailrtc_t *rtc = calloc(1, sizeof(*rtc));
    CHECK(rtc != NULL);
    tailrtc_mutex_init(&rtc->send_lock);
    tailrtc_rtp_sender_init(&rtc->rtp_sender, 123u, 104u, 1180u);
    tailrtc_rtp_sender_set_playout_delay(&rtc->rtp_sender, 5u);
    atomic_store(&rtc->audio_enabled, 1);
    tailrtc_update_playout_delay(rtc, 1.0);
    check_playout(rtc, 0u);

    rtc->last_audio_send_us = tailrtc_now_us();
    tailrtc_update_playout_delay(rtc, 1.0);
    check_playout(rtc, 8u);
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 11u);
    tailrtc_update_playout_delay(rtc, 60.0);
    check_playout(rtc, 20u);
    tailrtc_update_playout_delay(rtc, 140.0);
    check_playout(rtc, 35u);
    rtc->bwe.qdelay_ms = 25.0;
    tailrtc_update_playout_delay(rtc, 2.0);
    check_playout(rtc, 35u);
    rtc->bwe.qdelay_ms = 0.0;

    atomic_store(&rtc->audio_enabled, 0);
    tailrtc_drain_audio_ring(rtc);
    check_playout(rtc, 0u);
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 0u);

    atomic_store(&rtc->audio_enabled, 1);
    rtc->last_audio_send_us = tailrtc_now_us();
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 11u);
    rtc->last_audio_send_us = tailrtc_now_us() - 2000001ULL;
    tailrtc_drain_audio_ring(rtc);
    check_playout(rtc, 0u);
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 0u);

#if defined(__APPLE__)
    uint64_t host_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    uint64_t host_ns = tailrtc_now_ms() * 1000000ULL;
#endif
    host_ns -= 17000000ULL;
    tailrtc_set_media_clock(rtc, host_ns);
    uint64_t anchor_ms = rtc->rtp_sender.clock_mono_ms;
    CHECK(anchor_ms == host_ns / 1000000ULL);
    uint64_t now_ms;
    do {
        now_ms = tailrtc_media_now_ms();
    } while (now_ms < anchor_ms + 2u);
    CHECK(now_ms - anchor_ms < 1000u);
    uint8_t sr[28];
    const uint32_t rates[] = {90000u, 48000u};
    const uint64_t ticks[] = {now_ms, now_ms + 17u, now_ms + 2000u};
    for (size_t stream = 0; stream < 2u; stream++) {
        tailrtc_rtp_sender_t *sender = stream ? &rtc->audio_rtp_sender : &rtc->rtp_sender;
        uint32_t rate = rates[stream];
        uint32_t anchor = (uint32_t)((host_ns / 1000000000ULL) * rate +
                          (host_ns % 1000000000ULL) * rate / 1000000000ULL);
        sender->last_rtp_ts = 0xDEADBEEFu;
        sender->last_rtp_mono_ms = now_ms;
        for (size_t tick = 0; tick < 3u; tick++) {
            CHECK(tailrtc_rtcp_build_sr_clock(sender, rate, 1700000000000000ULL + tick * 10000000ULL,
                  ticks[tick], sr, sizeof(sr)) == 28);
            uint32_t expected = anchor + (uint32_t)((ticks[tick] - anchor_ms) * rate / 1000ULL);
            CHECK(tailrtc_rd_be32(sr + 16) == expected);
        }
    }
    tailrtc_mutex_destroy(&rtc->send_lock);
    free(rtc);
}
