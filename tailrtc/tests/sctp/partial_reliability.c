#include "support.h"
static int has_tlv_param(const uint8_t *params, size_t len, uint16_t want_type, uint16_t want_len)
{
    size_t off = 0u;
    while (off + 4u <= len) {
        uint16_t ptype = get_be16(params + off);
        uint16_t plen = get_be16(params + off + 2u);
        if (plen < 4u || off + plen > len) {
            break;
        }
        if (ptype == want_type && plen == want_len) {
            return 1;
        }
        size_t step = ((size_t)plen + 3u) & ~3u;
        if (step > len - off) {
            break;
        }
        off += step;
    }
    return 0;
}

static size_t build_forward_tsn_pkt(uint8_t *out, size_t cap, uint32_t vtag,
                                    uint32_t new_cum_tsn,
                                    const uint16_t *sids, const uint16_t *sseqs,
                                    size_t num_streams)
{
    uint8_t chunk[8 + 16 * 4];
    size_t clen = 8u + num_streams * 4u;
    CHECK(clen <= sizeof(chunk));
    chunk[0] = 192u; /* FORWARD-TSN (0xC0) */
    chunk[1] = 0u;
    put_be16(chunk + 2u, (uint16_t)clen);
    put_be32(chunk + 4u, new_cum_tsn);
    for (size_t i = 0; i < num_streams; i++) {
        put_be16(chunk + 8u + i * 4u, sids[i]);
        put_be16(chunk + 10u + i * 4u, sseqs[i]);
    }
    return build_raw_sctp_pkt(out, cap, vtag, chunk, clen);
}

void test_pr_sctp_and_dual_channel(void)
{
    /* 1. Verify Forward-TSN-Supported (0xC000, len=4) in INIT and INIT-ACK */
    sctp_ep_t cli, srv;
    sctp_ep_init(&cli, 1);
    sctp_ep_init(&srv, 0);
    uint64_t now_ms = 30000ULL;

    tailrtc_sctp_start(cli.sctp, now_ms);
    CHECK(cli.wire->head - cli.wire->tail == 1u);
    pkt_slot_t *init_pkt = &cli.wire->pkts[cli.wire->tail % WIRE_CAP];
    cli.wire->tail++;
    CHECK(init_pkt->len >= 12u + 24u);
    CHECK(init_pkt->data[12] == 1u); /* INIT */
    uint16_t init_clen = get_be16(init_pkt->data + 14u);
    CHECK(init_clen >= 24u);
    CHECK(has_tlv_param(init_pkt->data + 12u + 20u, (size_t)init_clen - 20u, 0xC000u, 4u) == 1);

    /* Feed INIT to server -> verify INIT-ACK also advertises Forward-TSN-Supported */
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, init_pkt->data, init_pkt->len, now_ms) == 0);
    CHECK(srv.wire->head - srv.wire->tail == 1u);
    pkt_slot_t *ack_pkt = &srv.wire->pkts[srv.wire->tail % WIRE_CAP];
    CHECK(ack_pkt->data[12] == 2u); /* INIT-ACK */
    uint16_t ack_clen = get_be16(ack_pkt->data + 14u);
    CHECK(ack_clen >= 24u + 48u + 4u);
    CHECK(has_tlv_param(ack_pkt->data + 12u + 20u, (size_t)ack_clen - 20u, 0xC000u, 4u) == 1);

    /* Complete handshake */
    pump_wires(cli.sctp, cli.wire, srv.sctp, srv.wire, &now_ms, 10);
    CHECK(tailrtc_sctp_is_established(cli.sctp) == 1);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 1);

    /* 5a. Open "input" on stream 0, then "mouse" on stream 2:
     * outbound server messages MUST remain on stream 0 ("input"). */
    uint8_t open_input[12 + 5];
    memset(open_input, 0, sizeof(open_input));
    open_input[0] = 0x03u; /* DCEP_TYPE_OPEN */
    open_input[9] = 5u;
    memcpy(open_input + 12, "input", 5);
    CHECK(tailrtc_sctp_send_message(cli.sctp, 0u, 50u, open_input, sizeof(open_input), now_ms) == 0);
    pump_wires(cli.sctp, cli.wire, srv.sctp, srv.wire, &now_ms, 10);
    CHECK(srv.ctx->dc_open_count == 1);

    uint8_t open_mouse[12 + 5];
    memset(open_mouse, 0, sizeof(open_mouse));
    open_mouse[0] = 0x03u; /* DCEP_TYPE_OPEN */
    open_mouse[1] = 0x81u; /* PARTIAL_RELIABLE_REXMIT_UNORDERED */
    open_mouse[9] = 5u;
    memcpy(open_mouse + 12, "mouse", 5);
    CHECK(tailrtc_sctp_send_message(cli.sctp, 2u, 50u, open_mouse, sizeof(open_mouse), now_ms) == 0);
    pump_wires(cli.sctp, cli.wire, srv.sctp, srv.wire, &now_ms, 10);
    CHECK(srv.ctx->dc_open_count == 2);

    srv.wire->tail = srv.wire->head;
    CHECK(tailrtc_sctp_enqueue_text(srv.sctp, "cursor", 6u) == 0);
    tailrtc_sctp_tick(srv.sctp, now_ms);
    CHECK(srv.wire->head - srv.wire->tail == 1u);
    pkt_slot_t *out_pkt = &srv.wire->pkts[srv.wire->tail % WIRE_CAP];
    CHECK(out_pkt->data[12] == 0u); /* DATA */
    CHECK(get_be16(out_pkt->data + 12u + 8u) == 0u); /* stream_id == 0 ("input"), NOT 2! */

    sctp_ep_destroy(&cli);
    sctp_ep_destroy(&srv);

    /* 5b. If "mouse" (stream 2) opens BEFORE "input" (stream 0),
     * "mouse" must NOT set dc_open_atomic or route outbound text onto stream 2;
     * once "input" opens on stream 0, dc_open_atomic becomes 1 and outbound text goes on stream 0. */
    sctp_ep_init(&cli, 1);
    sctp_ep_init(&srv, 0);
    tailrtc_sctp_start(cli.sctp, now_ms);
    pump_wires(cli.sctp, cli.wire, srv.sctp, srv.wire, &now_ms, 10);
    CHECK(tailrtc_sctp_send_message(cli.sctp, 2u, 50u, open_mouse, sizeof(open_mouse), now_ms) == 0);
    pump_wires(cli.sctp, cli.wire, srv.sctp, srv.wire, &now_ms, 10);
    CHECK(srv.ctx->dc_open_count == 1);
    CHECK(tailrtc_sctp_is_dc_open(srv.sctp) == 0);
    CHECK(tailrtc_sctp_enqueue_text(srv.sctp, "early", 5u) == -2);
    CHECK(tailrtc_sctp_send_message(cli.sctp, 0u, 50u, open_input, sizeof(open_input), now_ms) == 0);
    pump_wires(cli.sctp, cli.wire, srv.sctp, srv.wire, &now_ms, 10);
    CHECK(srv.ctx->dc_open_count == 2);
    CHECK(tailrtc_sctp_is_dc_open(srv.sctp) == 1);
    srv.wire->tail = srv.wire->head;
    CHECK(tailrtc_sctp_enqueue_text(srv.sctp, "cursor2", 7u) == 0);
    tailrtc_sctp_tick(srv.sctp, now_ms);
    CHECK(srv.wire->head - srv.wire->tail == 1u);
    CHECK(get_be16(srv.wire->pkts[srv.wire->tail % WIRE_CAP].data + 12u + 8u) == 0u);
    sctp_ep_destroy(&cli);
    sctp_ep_destroy(&srv);

    /* 2, 3, 4. Synthetic peer tests for U|B|E fast-path, independent-stream B|E fast-path,
     * and RFC 3758 FORWARD-TSN handling. */
    sctp_ep_t s;
    sctp_ep_init(&s, 0);
    uint32_t srv_vtag = 0;
    uint32_t base_tsn = 500u;
    handshake_synthetic_peer(s.sctp, s.wire, 0xABCD1234u, base_tsn, now_ms, &srv_vtag, NULL, 1);

    uint8_t pkt[512];
    size_t plen;

    /* TSN 500: lost unordered mouse move on stream 2 (not fed yet) */

    /* 2. TSN 501: unordered U|B|E (flags=0x07) on stream 2 arrives across TSN 500 gap ->
     * MUST be delivered immediately with 0 ms HoL delay! */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, base_tsn + 1u,
                          2u, 0u, 51u, 0x07u, (const uint8_t *)"MOVE_1", 6u);
    CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
    CHECK(s.ctx->msg_count == 1);
    CHECK(s.ctx->last_msg_len == 6u && memcmp(s.ctx->last_msg, "MOVE_1", 6u) == 0);

    /* Duplicate of TSN 501 before catch-up must NOT re-deliver */
    CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
    CHECK(s.ctx->msg_count == 1);

    /* 3. TSN 502: ordered B|E (flags=0x03) on stream 0 ("input", ssn=0 == in_ssn[0]) arrives
     * while TSN 500 on stream 2 is still missing -> MUST be delivered immediately (0 ms HoL)! */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, base_tsn + 2u,
                          0u, 0u, 51u, 0x03u, (const uint8_t *)"CLICK_0", 7u);
    CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
    CHECK(s.ctx->msg_count == 2);
    CHECK(s.ctx->last_msg_len == 7u && memcmp(s.ctx->last_msg, "CLICK_0", 7u) == 0);

    /* TSN 504: ordered B|E on stream 0 with ssn=2 (while in_ssn[0]==1, ssn=1 missing) ->
     * MUST be buffered, NOT delivered out of order! */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, base_tsn + 4u,
                          0u, 2u, 51u, 0x03u, (const uint8_t *)"CLICK_2", 7u);
    CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
    CHECK(s.ctx->msg_count == 2);

    /* Now TSN 500 arrives late -> cum_tsn catches up through 500, 501, 502!
     * TSN 500 is delivered once; TSN 501 & 502 (already delivered) MUST NOT duplicate! */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, base_tsn + 0u,
                          2u, 0u, 51u, 0x07u, (const uint8_t *)"MOVE_0", 6u);
    CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
    CHECK(s.ctx->msg_count == 3);
    CHECK(s.ctx->last_msg_len == 6u && memcmp(s.ctx->last_msg, "MOVE_0", 6u) == 0);

    /* 4. TSN 503 (stream 0, ssn=1) is abandoned via RFC 3758 FORWARD-TSN(new_cum_tsn=503,
     * stream 0 -> sseq=1). This must advance peer_cum_tsn to 503, advance in_ssn[0] to 2,
     * drain buffered TSN 504 ("CLICK_2", ssn=2 -> in_ssn[0]=3), and send SACK with cum_tsn=504! */
    s.wire->tail = s.wire->head;
    uint16_t f_sids[1] = {0u};
    uint16_t f_sseqs[1] = {1u};
    plen = build_forward_tsn_pkt(pkt, sizeof(pkt), srv_vtag, base_tsn + 3u, f_sids, f_sseqs, 1u);
    CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
    CHECK(s.ctx->msg_count == 4);
    CHECK(s.ctx->last_msg_len == 7u && memcmp(s.ctx->last_msg, "CLICK_2", 7u) == 0);
    CHECK(s.wire->head - s.wire->tail == 1u);
    pkt_slot_t *sack = &s.wire->pkts[s.wire->tail % WIRE_CAP];
    CHECK(sack->data[12] == 3u); /* SACK */
    CHECK(get_be32(sack->data + 12u + 4u) == base_tsn + 4u); /* cum_tsn == 504 */

    /* Verify in_ssn[0] is now 3: TSN 506 (stream 0, ssn=3) across a missing TSN 505 gap
     * delivers immediately via Fast-path B! */
    plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, base_tsn + 6u,
                          0u, 3u, 51u, 0x03u, (const uint8_t *)"CLICK_3", 7u);
    CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
    CHECK(s.ctx->msg_count == 5);
    CHECK(s.ctx->last_msg_len == 7u && memcmp(s.ctx->last_msg, "CLICK_3", 7u) == 0);

    /* Forward-TSN skipping only missing unordered TSN 505 (no stream pairs) advances
     * cum_tsn cleanly to 506 without duplicating CLICK_3! */
    s.wire->tail = s.wire->head;
    plen = build_forward_tsn_pkt(pkt, sizeof(pkt), srv_vtag, base_tsn + 5u, NULL, NULL, 0u);
    CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
    CHECK(s.ctx->msg_count == 5);
    CHECK(s.wire->head - s.wire->tail == 1u);
    CHECK(get_be32(s.wire->pkts[s.wire->tail % WIRE_CAP].data + 12u + 4u) == base_tsn + 6u);

    sctp_ep_destroy(&s);
}

void test_pr_sctp_ooo_and_forward_tsn_edge_cases(void)
{
    uint64_t now_ms = 40000ULL;
    uint8_t pkt[512];
    size_t plen;

    /* 1. Large FORWARD-TSN (gap >= 128) wrapping ring index 0 delivers fragmented
     * reliable message in exact ascending TSN order without dropping it. */
    {
        sctp_ep_t s;
        sctp_ep_init(&s, 0);
        uint32_t srv_vtag = 0;
        uint32_t base_tsn = 500u; /* 511&127==127, 512&127==0, 513&127==1 */
        handshake_synthetic_peer(s.sctp, s.wire, 0x13572468u, base_tsn, now_ms, &srv_vtag, NULL, 1);

        /* TSN 500 is missing; feed 3-fragment message spanning ring wrap at 511, 512, 513 */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 511u,
                              0u, 0u, 51u, 0x02u, (const uint8_t *)"PART1_", 6u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 512u,
                              0u, 0u, 51u, 0x00u, (const uint8_t *)"PART2_", 6u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 513u,
                              0u, 0u, 51u, 0x01u, (const uint8_t *)"PART3", 5u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 0);

        /* FORWARD-TSN with gap = 650 - 499 = 151 >= 128 */
        s.wire->tail = s.wire->head;
        plen = build_forward_tsn_pkt(pkt, sizeof(pkt), srv_vtag, 650u, NULL, NULL, 0u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 1);
        CHECK(s.ctx->last_msg_len == 17u);
        CHECK(memcmp(s.ctx->last_msg, "PART1_PART2_PART3", 17u) == 0);
        CHECK(s.wire->head - s.wire->tail == 1u);
        CHECK(get_be32(s.wire->pkts[s.wire->tail % WIRE_CAP].data + 12u + 4u) == 650u);

        sctp_ep_destroy(&s);
    }

    /* 2. Abandoned fragmented message (BEGIN 501 + missing 502 + END 503 + FORWARD-TSN 503)
     * must be discarded and must NOT deliver truncated "BEGINEND". */
    {
        sctp_ep_t s;
        sctp_ep_init(&s, 0);
        uint32_t srv_vtag = 0;
        uint32_t base_tsn = 500u;
        handshake_synthetic_peer(s.sctp, s.wire, 0x24681357u, base_tsn, now_ms, &srv_vtag, NULL, 1);

        /* TSN 500 missing; TSN 501 = BEGIN, TSN 502 missing, TSN 503 = END */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 501u,
                              0u, 0u, 51u, 0x02u, (const uint8_t *)"BEGIN", 5u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 503u,
                              0u, 0u, 51u, 0x01u, (const uint8_t *)"END", 3u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 0);

        uint16_t f_sids[1] = {0u};
        uint16_t f_sseqs[1] = {0u};
        plen = build_forward_tsn_pkt(pkt, sizeof(pkt), srv_vtag, 503u, f_sids, f_sseqs, 1u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 0);

        /* Next valid message at TSN 504 (SSN 1) delivers cleanly */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 504u,
                              0u, 1u, 51u, 0x03u, (const uint8_t *)"AFTER", 5u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 1);
        CHECK(s.ctx->last_msg_len == 5u && memcmp(s.ctx->last_msg, "AFTER", 5u) == 0);

        sctp_ep_destroy(&s);
    }

    /* 3. Out-of-order stream 0 arrival behind missing mouse TSN 500:
     * TSN 502 (SSN 1) arrives first, then TSN 501 (SSN 0) -> immediately delivers
     * BOTH SSN 0 and SSN 1 in order without waiting for TSN 500! */
    {
        sctp_ep_t s;
        sctp_ep_init(&s, 0);
        uint32_t srv_vtag = 0;
        uint32_t base_tsn = 500u;
        handshake_synthetic_peer(s.sctp, s.wire, 0x99887766u, base_tsn, now_ms, &srv_vtag, NULL, 1);

        /* TSN 500 (mouse on stream 2) is missing; TSN 502 (SSN 1) arrives first */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 502u,
                              0u, 1u, 51u, 0x03u, (const uint8_t *)"SSN_1", 5u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 0);

        /* TSN 501 (SSN 0) arrives next -> delivers SSN_0 then releases buffered SSN_1 */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 501u,
                              0u, 0u, 51u, 0x03u, (const uint8_t *)"SSN_0", 5u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 2);
        CHECK(s.ctx->ordered_log_count == 2);
        CHECK(strcmp(s.ctx->ordered_log[0], "SSN_0") == 0);
        CHECK(strcmp(s.ctx->ordered_log[1], "SSN_1") == 0);

        /* Late TSN 500 arrives -> delivers MOUSE_0 only, no duplicate SSN_0/SSN_1 */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 500u,
                              2u, 0u, 51u, 0x07u, (const uint8_t *)"MOUSE_0", 7u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 3);
        CHECK(s.ctx->ordered_log_count == 3);
        CHECK(strcmp(s.ctx->ordered_log[2], "MOUSE_0") == 0);

        sctp_ep_destroy(&s);
    }

    /* 4. Contiguous stream 0 arrival releasing buffered SSN 1 across missing mouse TSN 501:
     * TSN 502 (stream 0, SSN 1) arrives first, then TSN 500 (stream 0, SSN 0, contiguous!)
     * with TSN 501 (mouse) missing -> MUST deliver BOTH SSN 0 and SSN 1 immediately! */
    {
        sctp_ep_t s;
        sctp_ep_init(&s, 0);
        uint32_t srv_vtag = 0;
        uint32_t base_tsn = 500u;
        handshake_synthetic_peer(s.sctp, s.wire, 0x77665544u, base_tsn, now_ms, &srv_vtag, NULL, 1);

        /* TSN 502 (stream 0, SSN 1) arrives first -> buffered */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 502u,
                              0u, 1u, 51u, 0x03u, (const uint8_t *)"SSN_1", 5u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 0);

        /* TSN 500 (stream 0, SSN 0, contiguous diff==1) arrives with TSN 501 missing ->
         * MUST deliver BOTH SSN_0 and SSN_1 immediately! */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 500u,
                              0u, 0u, 51u, 0x03u, (const uint8_t *)"SSN_0", 5u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 2);
        CHECK(s.ctx->ordered_log_count == 2);
        CHECK(strcmp(s.ctx->ordered_log[0], "SSN_0") == 0);
        CHECK(strcmp(s.ctx->ordered_log[1], "SSN_1") == 0);

        /* Late TSN 501 (mouse) arrives -> delivers MOUSE_1 only, no duplicate SSN_1 */
        plen = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 501u,
                              2u, 0u, 51u, 0x07u, (const uint8_t *)"MOUSE_1", 7u);
        CHECK(tailrtc_sctp_feed_packet(s.sctp, pkt, plen, now_ms) == 0);
        CHECK(s.ctx->msg_count == 3);
        CHECK(s.ctx->ordered_log_count == 3);
        CHECK(strcmp(s.ctx->ordered_log[2], "MOUSE_1") == 0);

        sctp_ep_destroy(&s);
    }
}

