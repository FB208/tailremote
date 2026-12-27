#include "sctp/support.h"

void test_sctp_receive_credit_and_gap_limit(void);
void test_sctp_input_burst_across_loss(void);
void test_sctp_input_loss_reorder_soak(void);
void test_sctp_bidirectional_loss_recovery(void);
void test_abort_vtag_validation(void);
void test_pr_sctp_and_dual_channel(void);
void test_pr_sctp_ooo_and_forward_tsn_edge_cases(void);

static void test_crc32c(void)
{
    /* RFC 3309 / Castagnoli standard check vector */
    const uint8_t vec[] = "123456789";
    uint32_t crc = tailrtc_crc32c(vec, 9u);
    CHECK(crc == 0xE3069283u);
    CHECK(tailrtc_crc32c((const uint8_t *)"", 0u) == 0x00000000u);
}

static void test_malformed_packets(tailrtc_sctp_t *srv)
{
    uint64_t now = 1000ULL;
    /* Too short */
    uint8_t tiny[8] = {0};
    CHECK(tailrtc_sctp_feed_packet(srv, NULL, 16, now) < 0);
    CHECK(tailrtc_sctp_feed_packet(srv, tiny, sizeof(tiny), now) < 0);

    /* Bad CRC */
    uint8_t bad_crc[32];
    memset(bad_crc, 0, sizeof(bad_crc));
    bad_crc[12] = 1; /* INIT */
    bad_crc[15] = 20;
    CHECK(tailrtc_sctp_feed_packet(srv, bad_crc, sizeof(bad_crc), now) == -2);

    /* Valid CRC but truncated chunk length (clen = 2 < 4) */
    uint8_t trunc[16];
    memset(trunc, 0, sizeof(trunc));
    trunc[12] = 1;
    trunc[14] = 0;
    trunc[15] = 2; /* invalid chunk length */
    uint32_t crc = tailrtc_crc32c(trunc, sizeof(trunc));
    trunc[8] = (uint8_t)(crc & 0xFFu);
    trunc[9] = (uint8_t)((crc >> 8) & 0xFFu);
    trunc[10] = (uint8_t)((crc >> 16) & 0xFFu);
    trunc[11] = (uint8_t)((crc >> 24) & 0xFFu);
    CHECK(tailrtc_sctp_feed_packet(srv, trunc, sizeof(trunc), now) == -3);

    /* Valid CRC but chunk length > packet length */
    memset(trunc, 0, sizeof(trunc));
    trunc[12] = 1;
    trunc[14] = 0x01;
    trunc[15] = 0x00; /* 256 > 4 */
    crc = tailrtc_crc32c(trunc, sizeof(trunc));
    trunc[8] = (uint8_t)(crc & 0xFFu);
    trunc[9] = (uint8_t)((crc >> 8) & 0xFFu);
    trunc[10] = (uint8_t)((crc >> 16) & 0xFFu);
    trunc[11] = (uint8_t)((crc >> 24) & 0xFFu);
    CHECK(tailrtc_sctp_feed_packet(srv, trunc, sizeof(trunc), now) == -3);
}

static void test_cookie_echo_adversarial(void)
{
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);

    uint64_t t0 = 100000ULL;
    uint32_t srv_vtag = 0;
    uint8_t cookie[48];
    handshake_synthetic_peer(srv.sctp, srv.wire, 0x12345678u, 1000u, t0, &srv_vtag, cookie, 0);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);

    uint8_t ce_chunk[4 + 48];
    uint8_t pkt[256];

    /* 1. Wrong outer verification tag */
    ce_chunk[0] = 10u; ce_chunk[1] = 0u; put_be16(ce_chunk + 2u, sizeof(ce_chunk));
    memcpy(ce_chunk + 4u, cookie, 48u);
    size_t plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag ^ 0x1u, ce_chunk, sizeof(ce_chunk));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, plen, t0 + 10ULL) == -4);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);

    /* 2. Tampered cookie body (bit flip in peer_rwnd) */
    memcpy(ce_chunk + 4u, cookie, 48u);
    ce_chunk[4u + 20u] ^= 0x01u;
    plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, ce_chunk, sizeof(ce_chunk));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, plen, t0 + 10ULL) == -4);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);

    /* 3. Tampered HMAC-SHA256 tag */
    memcpy(ce_chunk + 4u, cookie, 48u);
    ce_chunk[4u + 40u] ^= 0x80u;
    plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, ce_chunk, sizeof(ce_chunk));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, plen, t0 + 10ULL) == -4);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);

    /* 4. Expired cookie (> 60s) and pre-timestamp cookie (now_ms < cookie_ts) */
    memcpy(ce_chunk + 4u, cookie, 48u);
    plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, ce_chunk, sizeof(ce_chunk));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, plen, t0 + 60001ULL) == -4);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, plen, t0 - 1ULL) == -4);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);

    /* 5. Valid cookie within 60s window succeeds */
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, plen, t0 + 59999ULL) == 0);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 1);

    /* 6. After SHUTDOWN -> SCTP_STATE_CLOSED, COOKIE-ECHO MUST be rejected */
    uint8_t sd_chunk[8] = {7u, 0u, 0u, 8u, 0u, 0u, 0u, 0u};
    uint8_t sd_pkt[64];
    size_t sd_len = build_raw_sctp_pkt(sd_pkt, sizeof(sd_pkt), srv_vtag, sd_chunk, sizeof(sd_chunk));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, sd_pkt, sd_len, t0 + 59999ULL) == 0);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, plen, t0 + 59999ULL) == -4);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);

    sctp_ep_destroy(&srv);
}

static void test_fragment_mismatch_sack_hb_and_tsn_wrap(void)
{
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);
    tailrtc_sctp_t *server = srv.sctp;
    wire_queue_t *s_to_c = srv.wire;
    endpoint_ctx_t *s_ctx = srv.ctx;

    uint64_t now_ms = 5000ULL;
    uint32_t srv_vtag = 0;
    /* Start peer initial TSN at 0xFFFFFFFE to verify 32-bit TSN wraparound! */
    handshake_synthetic_peer(server, s_to_c, 0xCAFEBABEu, 0xFFFFFFFEu, now_ms, &srv_vtag, NULL, 1);

    uint8_t pkt[1500];
    size_t plen;

    /* 1. 32-bit TSN wraparound (0xFFFFFFFE -> 0x00000002) with out-of-order arrival */
    const uint32_t wrap_tsns[5] = {0xFFFFFFFEu, 0xFFFFFFFFu, 0x00000000u, 0x00000001u, 0x00000002u};
    const char *wrap_msgs[5] = {"M0", "M1", "M2", "M3", "M4"};
    /* Feed out-of-order: M1, M3, M4, then M0, then M2 */
    const int order[5] = {1, 3, 4, 0, 2};
    for (int i = 0; i < 5; i++) {
        int k = order[i];
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, wrap_tsns[k],
                              0u, (uint16_t)k, 51u, 0x03u,
                              (const uint8_t *)wrap_msgs[k], 2u);
        CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    }
    CHECK(s_ctx->ordered_log_count == 5);
    for (int i = 0; i < 5; i++) {
        CHECK(strcmp(s_ctx->ordered_log[i], wrap_msgs[i]) == 0);
    }
    /* Duplicate pre-wrap TSN 0xFFFFFFFE must be treated as duplicate, not re-delivered */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 0xFFFFFFFEu,
                          0u, 0u, 51u, 0x03u, (const uint8_t *)"DUP", 3u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_ctx->msg_count == 5);

    /* 2. Mismatched stream_id and stream_seq on continuation fragments */
    uint32_t next_tsn = 0x00000003u;
    /* Start B-only fragment on stream 0, ssn 10 */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, next_tsn++,
                          0u, 10u, 51u, 0x02u, (const uint8_t *)"AAA", 3u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    /* Continuation E-only with wrong stream_id=1 -> must reset & drop */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, next_tsn++,
                          1u, 10u, 51u, 0x01u, (const uint8_t *)"BBB", 3u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_ctx->msg_count == 5);
    /* Subsequent E-only with original stream_id=0, ssn=10 -> must also drop because state was reset */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, next_tsn++,
                          0u, 10u, 51u, 0x01u, (const uint8_t *)"CCC", 3u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_ctx->msg_count == 5);

    /* Start B-only fragment on stream 0, ssn 11 */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, next_tsn++,
                          0u, 11u, 51u, 0x02u, (const uint8_t *)"DDD", 3u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    /* Continuation E-only with wrong stream_seq=12 -> must reset & drop */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, next_tsn++,
                          0u, 12u, 51u, 0x01u, (const uint8_t *)"EEE", 3u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_ctx->msg_count == 5);

    /* Valid fragmented message after reset succeeds */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, next_tsn++,
                          0u, 13u, 51u, 0x02u, (const uint8_t *)"HELLO_", 6u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, next_tsn++,
                          0u, 13u, 51u, 0x01u, (const uint8_t *)"WORLD", 5u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_ctx->msg_count == 6);
    CHECK(s_ctx->last_msg_len == 11u && memcmp(s_ctx->last_msg, "HELLO_WORLD", 11u) == 0);

    /* 3. Truncated SACK gap blocks (num_gaps=5 but 0 gap block bytes) */
    uint8_t bad_sack[16];
    memset(bad_sack, 0, sizeof(bad_sack));
    bad_sack[0] = 3u; /* SACK */
    put_be16(bad_sack + 2u, 16u);
    put_be32(bad_sack + 4u, 0u);
    put_be32(bad_sack + 8u, 262144u);
    put_be16(bad_sack + 12u, 5u); /* claims 5 gap blocks (20 bytes) that don't exist */
    put_be16(bad_sack + 14u, 0u);
    plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, bad_sack, sizeof(bad_sack));
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);

    /* 4. Oversized PMTU-probe HEARTBEATs (1200-byte packet and 1384-byte chunk) must be
     * silently dropped without sending HEARTBEAT-ACK */
    s_to_c->tail = s_to_c->head;
    uint8_t pmtu_hb[1188]; /* 12-byte SCTP header + 1188-byte chunk = 1200-byte PMTU probe */
    memset(pmtu_hb, 0x41, sizeof(pmtu_hb));
    pmtu_hb[0] = 4u; /* HEARTBEAT */
    pmtu_hb[1] = 0u;
    put_be16(pmtu_hb + 2u, (uint16_t)sizeof(pmtu_hb));
    plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, pmtu_hb, sizeof(pmtu_hb));
    CHECK(plen == 1200u);
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_to_c->head == s_to_c->tail);

    uint8_t big_hb[1384];
    memset(big_hb, 0x42, sizeof(big_hb));
    big_hb[0] = 4u; /* HEARTBEAT */
    big_hb[1] = 0u;
    put_be16(big_hb + 2u, (uint16_t)sizeof(big_hb));
    plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, big_hb, sizeof(big_hb));
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_to_c->head == s_to_c->tail);

    /* Normal HEARTBEAT still elicits HEARTBEAT-ACK */
    uint8_t ok_hb[16];
    memset(ok_hb, 0x55, sizeof(ok_hb));
    ok_hb[0] = 4u;
    ok_hb[1] = 0u;
    put_be16(ok_hb + 2u, (uint16_t)sizeof(ok_hb));
    plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, ok_hb, sizeof(ok_hb));
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_to_c->head - s_to_c->tail == 1u);
    CHECK(s_to_c->pkts[s_to_c->tail % WIRE_CAP].data[12] == 5u); /* HEARTBEAT-ACK */

    sctp_ep_destroy(&srv);
}

static void test_dtls_want_write_retry(void)
{
    sctp_ep_t cli, srv;
    sctp_ep_init(&cli, 1);
    sctp_ep_init(&srv, 0);
    tailrtc_sctp_t *client = cli.sctp;
    tailrtc_sctp_t *server = srv.sctp;
    wire_queue_t *c_to_s = cli.wire;
    wire_queue_t *s_to_c = srv.wire;
    endpoint_ctx_t *c_ctx = cli.ctx;

    uint64_t now_ms = 2000ULL;
    tailrtc_sctp_start(client, now_ms);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 10);
    CHECK(tailrtc_sctp_is_established(client) == 1);
    CHECK(tailrtc_sctp_is_established(server) == 1);

    /* Open DCEP channel */
    uint8_t dcep_open[12 + 5];
    memset(dcep_open, 0, sizeof(dcep_open));
    dcep_open[0] = 0x03u;
    dcep_open[9] = 5u;
    memcpy(dcep_open + 12, "input", 5);
    CHECK(tailrtc_sctp_send_message(client, 0u, 50u, dcep_open, sizeof(dcep_open), now_ms) == 0);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 10);
    CHECK(tailrtc_sctp_is_dc_open(server) == 1);

    /* Simulate 4 consecutive DTLS WANT_WRITE (rc == 0) returns on server -> client:
     * tick 1 calls sctp_flush_tx twice (drain_user_queue + tick), ticks 2 & 3 call it once each. */
    s_to_c->tail = s_to_c->head;
    s_to_c->want_write_count = 4;
    const char *payload = "WANT_WRITE_RETRY_PAYLOAD";
    CHECK(tailrtc_sctp_enqueue_text(server, payload, strlen(payload)) == 0);

    /* First 3 ticks consume all 4 WANT_WRITE returns: no packet emitted, tx_next_send must NOT advance */
    for (int i = 0; i < 3; i++) {
        tailrtc_sctp_tick(server, now_ms);
        CHECK(s_to_c->head == s_to_c->tail);
    }
    CHECK(s_to_c->want_write_count == 0);
    /* 4th tick at the EXACT SAME timestamp (well before 200ms RTO!) must immediately flush the chunk */
    tailrtc_sctp_tick(server, now_ms);
    CHECK(s_to_c->head - s_to_c->tail == 1u);

    /* Deliver to client and verify integrity */
    pkt_slot_t *p = &s_to_c->pkts[s_to_c->tail % WIRE_CAP];
    s_to_c->tail++;
    CHECK(tailrtc_sctp_feed_packet(client, p->data, p->len, now_ms) == 0);
    CHECK(c_ctx->msg_count == 1);
    CHECK(c_ctx->last_msg_len == strlen(payload));
    CHECK(memcmp(c_ctx->last_msg, payload, strlen(payload)) == 0);

    sctp_ep_destroy(&cli);
    sctp_ep_destroy(&srv);
}

static size_t build_sack_pkt(uint8_t *out, size_t cap, uint32_t vtag,
                             uint32_t cum_tsn, uint32_t a_rwnd,
                             const uint16_t *gap_starts, const uint16_t *gap_ends,
                             uint16_t num_gaps)
{
    uint8_t chunk[16 + 32 * 4];
    size_t clen = 16u + (size_t)num_gaps * 4u;
    CHECK(clen <= sizeof(chunk));
    memset(chunk, 0, clen);
    chunk[0] = 3u; /* SACK */
    chunk[1] = 0u;
    put_be16(chunk + 2u, (uint16_t)clen);
    put_be32(chunk + 4u, cum_tsn);
    put_be32(chunk + 8u, a_rwnd);
    put_be16(chunk + 12u, num_gaps);
    put_be16(chunk + 14u, 0u);
    for (uint16_t i = 0; i < num_gaps; i++) {
        put_be16(chunk + 16u + (size_t)i * 4u, gap_starts[i]);
        put_be16(chunk + 18u + (size_t)i * 4u, gap_ends[i]);
    }
    return build_raw_sctp_pkt(out, cap, vtag, chunk, clen);
}

static void test_withdrawn_sack_gap_ack(void)
{
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);
    tailrtc_sctp_t *server = srv.sctp;
    wire_queue_t *s_to_c = srv.wire;

    uint64_t now_ms = 10000ULL;
    uint32_t srv_vtag = 0;
    handshake_synthetic_peer(server, s_to_c, 0x11223344u, 100u, now_ms, &srv_vtag, NULL, 1);

    /* Send 3 chunks (TSN0, TSN1, TSN2) */
    uint8_t payload[2560];
    memset(payload, 'X', sizeof(payload));
    CHECK(tailrtc_sctp_send_message(server, 0u, 51u, payload, sizeof(payload), now_ms) == 0);
    CHECK(s_to_c->head - s_to_c->tail == 3u);

    /* Read the 3 sent TSNs */
    uint32_t tsn0 = get_be32(s_to_c->pkts[(s_to_c->tail + 0u) % WIRE_CAP].data + 16u);
    uint32_t tsn1 = get_be32(s_to_c->pkts[(s_to_c->tail + 1u) % WIRE_CAP].data + 16u);
    uint32_t tsn2 = get_be32(s_to_c->pkts[(s_to_c->tail + 2u) % WIRE_CAP].data + 16u);
    CHECK(tsn1 == tsn0 + 1u && tsn2 == tsn0 + 2u);
    s_to_c->tail = s_to_c->head;

    /* SACK 1: cum_tsn = tsn0, gap-acks tsn2 (offset 2..2) */
    uint8_t sack_pkt[128];
    uint16_t gs[1] = {2u};
    uint16_t ge[1] = {2u};
    size_t plen = build_sack_pkt(sack_pkt, sizeof(sack_pkt), srv_vtag, tsn0, 262144u, gs, ge, 1u);
    CHECK(tailrtc_sctp_feed_packet(server, sack_pkt, plen, now_ms + 10ULL) == 0);

    /* SACK 2: peer withdraws (reneges) gap ACK for tsn2 — cum_tsn still tsn0, 0 gaps */
    plen = build_sack_pkt(sack_pkt, sizeof(sack_pkt), srv_vtag, tsn0, 262144u, NULL, NULL, 0u);
    CHECK(tailrtc_sctp_feed_packet(server, sack_pkt, plen, now_ms + 20ULL) == 0);

    /* Advance past T3 RTO (200 ms): BOTH tsn1 AND reneged tsn2 must be retransmitted! */
    s_to_c->tail = s_to_c->head;
    tailrtc_sctp_tick(server, now_ms + 250ULL);
    CHECK(s_to_c->head - s_to_c->tail == 2u);
    uint32_t rtx0 = get_be32(s_to_c->pkts[(s_to_c->tail + 0u) % WIRE_CAP].data + 16u);
    uint32_t rtx1 = get_be32(s_to_c->pkts[(s_to_c->tail + 1u) % WIRE_CAP].data + 16u);
    CHECK(rtx0 == tsn1 && rtx1 == tsn2);

    sctp_ep_destroy(&srv);
}

static void test_zero_rwnd_probe(void)
{
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);
    tailrtc_sctp_t *server = srv.sctp;
    wire_queue_t *s_to_c = srv.wire;

    uint64_t now_ms = 20000ULL;
    uint32_t srv_vtag = 0;
    handshake_synthetic_peer(server, s_to_c, 0x55667788u, 200u, now_ms, &srv_vtag, NULL, 1);

    /* Send 1 chunk and ACK it with a_rwnd = 0 (peer receive window closed) */
    const uint8_t init_msg[] = "probe-setup";
    CHECK(tailrtc_sctp_send_message(server, 0u, 51u, init_msg, sizeof(init_msg), now_ms) == 0);
    CHECK(s_to_c->head - s_to_c->tail == 1u);
    uint32_t tsn0 = get_be32(s_to_c->pkts[s_to_c->tail % WIRE_CAP].data + 16u);
    s_to_c->tail = s_to_c->head;

    uint8_t sack_pkt[128];
    size_t plen = build_sack_pkt(sack_pkt, sizeof(sack_pkt), srv_vtag, tsn0, 0u, NULL, NULL, 0u);
    CHECK(tailrtc_sctp_feed_packet(server, sack_pkt, plen, now_ms + 10ULL) == 0);

    /* Enqueue a 5-chunk message while peer_a_rwnd == 0 and flight_bytes == 0:
     * MUST emit ONLY 1 zero-window probe packet, NOT a burst of 5! */
    uint8_t big_msg[5000];
    memset(big_msg, 'Z', sizeof(big_msg));
    CHECK(tailrtc_sctp_send_message(server, 0u, 51u, big_msg, sizeof(big_msg), now_ms + 20ULL) == 0);
    CHECK(s_to_c->head - s_to_c->tail == 1u);

    /* Additional ticks before T3 RTO must NOT send more chunks while flight_bytes > 0 */
    tailrtc_sctp_tick(server, now_ms + 50ULL);
    CHECK(s_to_c->head - s_to_c->tail == 1u);

    /* Once peer reopens window (a_rwnd = 65536), remaining 4 chunks flush immediately */
    uint32_t probe_tsn = get_be32(s_to_c->pkts[s_to_c->tail % WIRE_CAP].data + 16u);
    s_to_c->tail = s_to_c->head;
    plen = build_sack_pkt(sack_pkt, sizeof(sack_pkt), srv_vtag, probe_tsn, 65536u, NULL, NULL, 0u);
    CHECK(tailrtc_sctp_feed_packet(server, sack_pkt, plen, now_ms + 60ULL) == 0);
    CHECK(s_to_c->head - s_to_c->tail == 4u);

    sctp_ep_destroy(&srv);
}

static void test_peer_max_message_size_enforcement(void)
{
    tailrtc_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    tailrtc_t *rtc = tailrtc_create(&cfg);
    CHECK(rtc != NULL);

    const char *offer_small_mms =
        "v=0\r\n"
        "o=- 999 2 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0 1\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 104\r\n"
        "c=IN IP4 0.0.0.0\r\n"
        "a=ice-ufrag:mmsufrag\r\n"
        "a=ice-pwd:mmspassword1234567890123\r\n"
        "a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00\r\n"
        "a=setup:actpass\r\n"
        "a=mid:0\r\n"
        "a=recvonly\r\n"
        "a=rtcp-mux\r\n"
        "a=rtpmap:104 H264/90000\r\n"
        "a=fmtp:104 packetization-mode=1;profile-level-id=640032\r\n"
        "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
        "c=IN IP4 0.0.0.0\r\n"
        "a=mid:1\r\n"
        "a=sctp-port:5000\r\n"
        "a=max-message-size:1024\r\n";

    const char *host_ips[] = {"127.0.0.1"};
    char answer[4096];
    CHECK(tailrtc_handle_offer(rtc, offer_small_mms, host_ips, 1, answer, sizeof(answer)) == 0);

    char buf[2048];
    memset(buf, 'A', sizeof(buf));
    /* Exceeding peer's a=max-message-size:1024 must return -1 (size error), NOT -2 (not connected) */
    CHECK(tailrtc_send_datachannel(rtc, buf, 1025u) == -1);
    /* Within peer's 1024 limit passes size check and returns -2 (not connected yet) */
    CHECK(tailrtc_send_datachannel(rtc, buf, 1024u) == -2);

    tailrtc_destroy(rtc);
}

static void test_interactive_immediate_sack(void)
{
    sctp_ep_t server;
    sctp_ep_init(&server, 0);
    uint32_t vtag;
    uint8_t cookie[48], packet[512];
    uint64_t now = 1000;
    uint32_t tsn = 100;
    handshake_synthetic_peer(server.sctp, server.wire, 1234, tsn, now, &vtag, cookie, 1);
    const char *labels[] = {"input", "mouse", "bulk"};
    for (uint16_t sid = 0; sid < 3; sid++) {
        uint8_t open[32] = {3};
        size_t label_len = strlen(labels[sid]);
        put_be16(open + 8, (uint16_t)label_len);
        memcpy(open + 12, labels[sid], label_len);
        size_t len = build_data_pkt(packet, sizeof(packet), vtag, tsn++, sid, 0,
                                   50, 3, open, 12 + label_len);
        CHECK(tailrtc_sctp_feed_packet(server.sctp, packet, len, now) == 0);
        tailrtc_sctp_tick(server.sctp, now + 25);
        server.wire->tail = server.wire->head;
        now += 30;
        for (uint16_t seq = 1; seq <= 3; seq++) {
            const uint8_t move[10] = {1};
            len = build_data_pkt(packet, sizeof(packet), vtag, tsn++, sid, seq,
                                 53, 3, move, sizeof(move));
            int before = server.ctx->msg_count;
            CHECK(tailrtc_sctp_feed_packet(server.sctp, packet, len, now + 30) == 0);
            CHECK(server.ctx->msg_count == before + 1);
            CHECK(server.ctx->last_msg_len == sizeof(move));
            CHECK(memcmp(server.ctx->last_msg, move, sizeof(move)) == 0);
            if (sid < 2) {
                CHECK(server.wire->head - server.wire->tail == 1);
                pkt_slot_t *ack = &server.wire->pkts[server.wire->tail % WIRE_CAP];
                CHECK(ack->data[12] == 3);
                CHECK(get_be32(ack->data + 16) == tsn - 1);
                server.wire->tail = server.wire->head;
                tailrtc_sctp_tick(server.sctp, now + 31);
                CHECK(server.wire->head == server.wire->tail);
            } else if (seq == 1) {
                CHECK(server.wire->head == server.wire->tail);
                CHECK(tailrtc_sctp_next_timeout_ms(server.sctp, now + 35) == 15ULL);
                tailrtc_sctp_tick(server.sctp, now + 50);
                CHECK(server.wire->head - server.wire->tail == 1);
                server.wire->tail = server.wire->head;
                break;
            }
            now += 2;
        }
    }

    uint8_t bundled[128];
    uint8_t c1[28] = {0, 3, 0, 26};
    uint8_t c2[28] = {0, 3, 0, 26};
    put_be32(c1 + 4, tsn); put_be16(c1 + 8, 0); put_be16(c1 + 10, 4); put_be32(c1 + 12, 53);
    put_be32(c2 + 4, tsn + 1); put_be16(c2 + 8, 0); put_be16(c2 + 10, 5); put_be32(c2 + 12, 53);
    uint8_t both[56];
    memcpy(both, c1, 28);
    memcpy(both + 28, c2, 28);
    size_t blen = build_raw_sctp_pkt(bundled, sizeof(bundled), vtag, both, sizeof(both));
    tsn += 2;
    server.wire->tail = server.wire->head;
    CHECK(tailrtc_sctp_feed_packet(server.sctp, bundled, blen, now + 60) == 0);
    CHECK(server.wire->head - server.wire->tail == 1);
    CHECK(get_be32(server.wire->pkts[server.wire->tail % WIRE_CAP].data + 16) == tsn - 1);
    server.wire->tail = server.wire->head;

    uint8_t frag_pkt[1400];
    uint8_t frag_body[1024];
    memset(frag_body, 0x42, sizeof(frag_body));
    uint8_t fchunk[16 + 1024];
    memset(fchunk, 0, sizeof(fchunk));
    put_be16(fchunk + 2, 16 + 1024);
    put_be16(fchunk + 8, 0);
    put_be16(fchunk + 10, 6);
    put_be32(fchunk + 12, 53);
    memcpy(fchunk + 16, frag_body, sizeof(frag_body));

    fchunk[1] = 0x02u;
    put_be32(fchunk + 4, tsn++);
    blen = build_raw_sctp_pkt(frag_pkt, sizeof(frag_pkt), vtag, fchunk, sizeof(fchunk));
    CHECK(tailrtc_sctp_feed_packet(server.sctp, frag_pkt, blen, now + 70) == 0);
    CHECK(server.wire->head == server.wire->tail);

    fchunk[1] = 0x00u;
    put_be32(fchunk + 4, tsn++);
    blen = build_raw_sctp_pkt(frag_pkt, sizeof(frag_pkt), vtag, fchunk, sizeof(fchunk));
    CHECK(tailrtc_sctp_feed_packet(server.sctp, frag_pkt, blen, now + 71) == 0);
    CHECK(server.wire->head - server.wire->tail == 1);
    server.wire->tail = server.wire->head;

    fchunk[1] = 0x01u;
    put_be32(fchunk + 4, tsn++);
    blen = build_raw_sctp_pkt(frag_pkt, sizeof(frag_pkt), vtag, fchunk, sizeof(fchunk));
    CHECK(tailrtc_sctp_feed_packet(server.sctp, frag_pkt, blen, now + 72) == 0);
    CHECK(server.wire->head - server.wire->tail == 1);
    CHECK(get_be32(server.wire->pkts[server.wire->tail % WIRE_CAP].data + 16) == tsn - 1);
    server.wire->tail = server.wire->head;

    const uint8_t key_ev[5] = {5, 0, 0, 1, 'k'};
    blen = build_data_pkt(packet, sizeof(packet), vtag, tsn++, 4, 0, 53, 3, key_ev, sizeof(key_ev));
    CHECK(tailrtc_sctp_feed_packet(server.sctp, packet, blen, now + 75) == 0);
    CHECK(server.wire->head - server.wire->tail == 1);
    CHECK(get_be32(server.wire->pkts[server.wire->tail % WIRE_CAP].data + 16) == tsn - 1);

    sctp_ep_destroy(&server);
}

int main(void)
{
    test_crc32c();

    sctp_ep_t cli, srv;
    sctp_ep_init(&cli, 1);
    sctp_ep_init(&srv, 0);
    tailrtc_sctp_t *client = cli.sctp;
    tailrtc_sctp_t *server = srv.sctp;
    wire_queue_t *c_to_s = cli.wire;
    wire_queue_t *s_to_c = srv.wire;
    endpoint_ctx_t *c_ctx = cli.ctx;
    endpoint_ctx_t *s_ctx = srv.ctx;

    /* Adversarial malformed packets before handshake */
    test_malformed_packets(server);

    /* 1. 4-way handshake */
    uint64_t now_ms = 1000ULL;
    tailrtc_sctp_start(client, now_ms);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 10);
    CHECK(tailrtc_sctp_is_established(client) == 1);
    CHECK(tailrtc_sctp_is_established(server) == 1);

    /* 2. DCEP DATA_CHANNEL_OPEN ("input") -> DATA_CHANNEL_ACK */
    const char *label = "input";
    uint8_t dcep_open[12 + 5];
    memset(dcep_open, 0, sizeof(dcep_open));
    dcep_open[0] = 0x03u; /* DATA_CHANNEL_OPEN */
    dcep_open[1] = 0x00u; /* RELIABLE */
    dcep_open[9] = 5u;    /* label_len = 5 */
    memcpy(dcep_open + 12, label, 5);
    CHECK(tailrtc_sctp_send_message(client, 0u, 50u, dcep_open, sizeof(dcep_open), now_ms) == 0);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 10);
    CHECK(s_ctx->dc_open_count == 1);
    CHECK(strcmp(s_ctx->dc_label, "input") == 0);
    CHECK(tailrtc_sctp_is_dc_open(server) == 1);
    CHECK(tailrtc_sctp_is_dc_open(client) == 1);

    /* 3. Small bidirectional messages + empty string */
    const char *msg_c2s = "{\"type\":\"mouse-move\",\"x\":100}";
    CHECK(tailrtc_sctp_enqueue_text(client, msg_c2s, strlen(msg_c2s)) == 0);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 10);
    CHECK(s_ctx->msg_count == 1);
    CHECK(s_ctx->last_msg_len == strlen(msg_c2s));
    CHECK(memcmp(s_ctx->last_msg, msg_c2s, strlen(msg_c2s)) == 0);

    const char *msg_s2c = "{\"type\":\"cursor\",\"shape\":\"pointer\"}";
    CHECK(tailrtc_sctp_enqueue_text(server, msg_s2c, strlen(msg_s2c)) == 0);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 10);
    CHECK(c_ctx->msg_count == 1);
    CHECK(c_ctx->last_msg_len == strlen(msg_s2c));
    CHECK(memcmp(c_ctx->last_msg, msg_s2c, strlen(msg_s2c)) == 0);

    /* Empty string */
    CHECK(tailrtc_sctp_enqueue_text(server, "", 0u) == 0);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 10);
    CHECK(c_ctx->msg_count == 2);
    CHECK(c_ctx->last_msg_len == 0u);

    /* 4. 80 KiB fragmented message + ordering sentinel (clean, byte-for-byte integrity verified) */
    uint8_t *big = (uint8_t *)malloc(81920u);
    CHECK(big != NULL);
    for (size_t i = 0; i < 81920u; i++) {
        big[i] = (uint8_t)('A' + (i % 26u));
    }
    c_ctx->expected_80k = big;
    CHECK(tailrtc_sctp_enqueue_text(server, (const char *)big, 81920u) == 0);
    CHECK(tailrtc_sctp_enqueue_text(server, "ORDER_SENTINEL", 14u) == 0);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 40);
    CHECK(c_ctx->saw_80k == 1);
    CHECK(c_ctx->saw_80k_match == 1);
    CHECK(c_ctx->saw_sentinel == 1);
    CHECK(c_ctx->sentinel_after_80k == 1);

    /* 5. Simulated packet loss (~14% drops) + SACK + fast-rtx & T3-rtx retransmission on 80 KiB */
    c_ctx->saw_80k = 0;
    c_ctx->saw_80k_match = 0;
    c_ctx->saw_sentinel = 0;
    c_ctx->sentinel_after_80k = 0;
    s_to_c->drop_every_n = 7; /* drop every 7th packet from server -> client */
    s_to_c->dropped_count = 0;

    CHECK(tailrtc_sctp_enqueue_text(server, (const char *)big, 81920u) == 0);
    CHECK(tailrtc_sctp_enqueue_text(server, "ORDER_SENTINEL", 14u) == 0);
    pump_wires(client, c_to_s, server, s_to_c, &now_ms, 200);
    CHECK(s_to_c->dropped_count >= 5);
    CHECK(c_ctx->saw_80k == 1);
    CHECK(c_ctx->saw_80k_match == 1);
    CHECK(c_ctx->saw_sentinel == 1);
    CHECK(c_ctx->sentinel_after_80k == 1);

    /* Oversized message rejected cleanly */
    CHECK(tailrtc_sctp_enqueue_text(server, (const char *)big, TAILRTC_SCTP_MAX_MSG_SIZE + 1u) < 0);

    free(big);
    sctp_ep_destroy(&cli);
    sctp_ep_destroy(&srv);

    test_sctp_receive_credit_and_gap_limit();
    test_sctp_input_burst_across_loss();
    test_sctp_input_loss_reorder_soak();
    test_sctp_bidirectional_loss_recovery();
    test_abort_vtag_validation();
    test_interactive_immediate_sack();
    test_cookie_echo_adversarial();
    test_fragment_mismatch_sack_hb_and_tsn_wrap();
    test_dtls_want_write_retry();
    test_withdrawn_sack_gap_ack();
    test_zero_rwnd_probe();
    test_peer_max_message_size_enforcement();
    test_pr_sctp_and_dual_channel();
    test_pr_sctp_ooo_and_forward_tsn_edge_cases();

    printf("test_sctp: PASS\n");
    return 0;
}
