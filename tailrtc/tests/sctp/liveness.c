#include "support.h"

void test_sctp_input_loss_reorder_soak(void)
{
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);
    uint64_t now = 10000u;
    uint32_t vtag = 0u;
    uint32_t tsn = 0xffffff00u;
    handshake_synthetic_peer(srv.sctp, srv.wire, 0x108108u, tsn, now, &vtag, NULL, 1);
    uint8_t pkt[128];
    uint8_t input[5] = {5u, 0u, 0u, 1u, 'A'};
    uint8_t mouse[10] = {1u};
    uint16_t ssn = 0u;
    for (unsigned round = 0u; round < 100000u; round++) {
        /* Missing unordered TSN, two reordered reliable keys, then a mouse move. */
        size_t len = build_data_pkt(pkt, sizeof(pkt), vtag, tsn + 2u,
                                   0u, (uint16_t)(ssn + 1u), 53u, 3u, input, sizeof(input));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
        CHECK(srv.ctx->msg_count == (int)(round * 3u));
        len = build_data_pkt(pkt, sizeof(pkt), vtag, tsn + 1u,
                             0u, ssn, 53u, 3u, input, sizeof(input));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
        CHECK(srv.ctx->msg_count == (int)(round * 3u + 2u));
        len = build_data_pkt(pkt, sizeof(pkt), vtag, tsn + 3u,
                             2u, 0u, 53u, 7u, mouse, sizeof(mouse));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
        CHECK(srv.ctx->msg_count == (int)(round * 3u + 3u));
        /* Browser abandons the lost mouse packet with FORWARD-TSN. */
        uint8_t forward[8] = {192u, 0u, 0u, 8u};
        put_be32(forward + 4u, tsn);
        len = build_raw_sctp_pkt(pkt, sizeof(pkt), vtag, forward, sizeof(forward));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
        CHECK(srv.ctx->msg_count == (int)(round * 3u + 3u));
        CHECK(get_be32(srv.wire->pkts[(srv.wire->head - 1u) % WIRE_CAP].data + 16u) == tsn + 3u);
        srv.wire->tail = srv.wire->head;
        tailrtc_sctp_tick(srv.sctp, now);
        now += 25u;
        tsn += 4u;
        ssn = (uint16_t)(ssn + 2u);
    }
    CHECK(tailrtc_sctp_is_established(srv.sctp));
    CHECK(srv.ctx->msg_count == 300000);
    printf("SCTP soak: 2500 virtual seconds, 100000 mouse drops, 200000 reordered keys, TSN/SSN wrap: PASS\n");
    sctp_ep_destroy(&srv);
}

void test_sctp_bidirectional_loss_recovery(void)
{
    sctp_ep_t a, b;
    sctp_ep_init(&a, 1);
    sctp_ep_init(&b, 0);
    uint64_t now = 10000u;
    tailrtc_sctp_start(a.sctp, now);
    pump_wires(a.sctp, a.wire, b.sctp, b.wire, &now, 10);
    a.wire->drop_every_n = 3;
    b.wire->drop_every_n = 4;
    uint8_t message[1024] = {5u};
    for (unsigned i = 0u; i < 300u; i++) {
        CHECK(tailrtc_sctp_send_message(a.sctp, 0u, 53u, message, sizeof(message), now) == 0);
    }
    /* Drop all packets during a five-second SCTP outage. */
    for (unsigned i = 0u; i < 50u; i++) {
        a.wire->tail = a.wire->head;
        b.wire->tail = b.wire->head;
        now += 100u;
        tailrtc_sctp_tick(a.sctp, now);
        tailrtc_sctp_tick(b.sctp, now);
    }
    a.wire->tail = a.wire->head;
    b.wire->tail = b.wire->head;
    pump_wires(a.sctp, a.wire, b.sctp, b.wire, &now, 10000);
    CHECK(b.ctx->msg_count == 300);
    CHECK(a.wire->dropped_count > 0);
    CHECK(b.wire->dropped_count > 0);
    CHECK(tailrtc_sctp_is_established(a.sctp));
    CHECK(tailrtc_sctp_is_established(b.sctp));
    printf("SCTP outage: 5 seconds, DATA loss 1/3, SACK loss 1/4, 300 reliable messages recovered: PASS\n");
    sctp_ep_destroy(&a);
    sctp_ep_destroy(&b);
}

static size_t build_abort_pkt(uint8_t *out, size_t cap, uint32_t vtag, uint8_t flags)
{
    uint8_t abort_chunk[4] = {6u, flags, 0u, 4u};
    return build_raw_sctp_pkt(out, cap, vtag, abort_chunk, sizeof(abort_chunk));
}

void test_abort_vtag_validation(void)
{
    uint8_t pkt[128];
    uint64_t now = 20000u;

    /* 1. ESTABLISHED: reject invalid T/vtag combinations; accept T=0 with local_vtag (ignoring reserved bits). */
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);
    uint32_t srv_vtag = 0u;
    uint32_t peer_vtag = 0x55AA1234u;
    handshake_synthetic_peer(srv.sctp, srv.wire, peer_vtag, 100u, now, &srv_vtag, NULL, 1);
    CHECK(srv_vtag != peer_vtag);

    size_t len = build_abort_pkt(pkt, sizeof(pkt), 0u, 0x00u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), srv_vtag ^ 1u, 0x00u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), peer_vtag, 0x00u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), 0u, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), peer_vtag ^ 1u, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), srv_vtag, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 1);

    /* Association still processes DATA after rejected ABORTs. */
    uint8_t msg[4] = {'p', 'i', 'n', 'g'};
    len = build_data_pkt(pkt, sizeof(pkt), srv_vtag, 100u, 0u, 0u, 53u, 3u, msg, sizeof(msg));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
    CHECK(srv.ctx->msg_count == 1);

    /* Valid T=0 ABORT with reserved upper bits set closes association and clears delayed SACK. */
    srv.wire->tail = srv.wire->head;
    len = build_abort_pkt(pkt, sizeof(pkt), srv_vtag, 0xFEu);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);
    CHECK(tailrtc_sctp_is_dc_open(srv.sctp) == 0);
    tailrtc_sctp_tick(srv.sctp, now + 5000u);
    CHECK(srv.wire->head == srv.wire->tail);

    /* CLOSED: reject both (local_vtag, T=0) and (peer_vtag, T=1) even while peer_vtag is still populated. */
    len = build_abort_pkt(pkt, sizeof(pkt), srv_vtag, 0x00u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), peer_vtag, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    sctp_ep_destroy(&srv);

    /* 2. ESTABLISHED: valid T=1 ABORT with peer_vtag and non-empty Error Cause body closes association. */
    sctp_ep_init(&srv, 0);
    handshake_synthetic_peer(srv.sctp, srv.wire, peer_vtag, 200u, now, &srv_vtag, NULL, 1);
    srv.wire->tail = srv.wire->head;
    uint8_t abort_with_cause[8] = {6u, 0x01u, 0u, 8u, 0u, 12u, 0u, 4u};
    len = build_raw_sctp_pkt(pkt, sizeof(pkt), peer_vtag, abort_with_cause, sizeof(abort_with_cause));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == 0);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 0);
    tailrtc_sctp_tick(srv.sctp, now + 5000u);
    CHECK(srv.wire->head == srv.wire->tail);
    sctp_ep_destroy(&srv);

    /* 3. COOKIE_WAIT: peer_vtag is 0, so T=1 with 0 or local_vtag must be discarded; T=0 with local_vtag accepted. */
    sctp_ep_t cli;
    sctp_ep_init(&cli, 1);
    tailrtc_sctp_start(cli.sctp, now);
    CHECK(cli.wire->head - cli.wire->tail == 1u);
    uint32_t cli_vtag = get_be32(cli.wire->pkts[cli.wire->tail % WIRE_CAP].data + 16u);
    CHECK(cli_vtag != 0u);
    cli.wire->tail = cli.wire->head;

    len = build_abort_pkt(pkt, sizeof(pkt), 0u, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(cli.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), cli_vtag, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(cli.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), cli_vtag ^ 1u, 0x00u);
    CHECK(tailrtc_sctp_feed_packet(cli.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), cli_vtag, 0x00u);
    CHECK(tailrtc_sctp_feed_packet(cli.sctp, pkt, len, now) == 0);
    tailrtc_sctp_tick(cli.sctp, now + 5000u);
    CHECK(cli.wire->head == cli.wire->tail);
    sctp_ep_destroy(&cli);

    /* 4. COOKIE_ECHOED: reject swapped flags; accept T=1 with peer_vtag. */
    sctp_ep_init(&cli, 1);
    sctp_ep_init(&srv, 0);
    tailrtc_sctp_start(cli.sctp, now);
    pkt_slot_t *init_pkt = &cli.wire->pkts[cli.wire->tail % WIRE_CAP];
    cli_vtag = get_be32(init_pkt->data + 16u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, init_pkt->data, init_pkt->len, now) == 0);
    cli.wire->tail++;
    pkt_slot_t *ack_pkt = &srv.wire->pkts[srv.wire->tail % WIRE_CAP];
    srv_vtag = get_be32(ack_pkt->data + 16u);
    CHECK(tailrtc_sctp_feed_packet(cli.sctp, ack_pkt->data, ack_pkt->len, now) == 0);
    srv.wire->tail++;
    cli.wire->tail = cli.wire->head; /* drop COOKIE_ECHO so client stays in COOKIE_ECHOED */

    len = build_abort_pkt(pkt, sizeof(pkt), srv_vtag, 0x00u);
    CHECK(tailrtc_sctp_feed_packet(cli.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), cli_vtag, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(cli.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), srv_vtag, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(cli.sctp, pkt, len, now) == 0);
    tailrtc_sctp_tick(cli.sctp, now + 5000u);
    CHECK(cli.wire->head == cli.wire->tail);
    sctp_ep_destroy(&cli);
    sctp_ep_destroy(&srv);

    /* 5. LISTEN: discard ABORTs and keep listening for valid COOKIE_ECHO. */
    sctp_ep_init(&srv, 0);
    uint8_t cookie[48];
    handshake_synthetic_peer(srv.sctp, srv.wire, peer_vtag, 300u, now, &srv_vtag, cookie, 0);
    len = build_abort_pkt(pkt, sizeof(pkt), 0u, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), srv_vtag, 0x00u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);
    len = build_abort_pkt(pkt, sizeof(pkt), peer_vtag, 0x01u);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now) == -4);

    uint8_t ce_chunk[4 + 48];
    ce_chunk[0] = 10u; /* COOKIE_ECHO */
    ce_chunk[1] = 0u;
    put_be16(ce_chunk + 2u, (uint16_t)sizeof(ce_chunk));
    memcpy(ce_chunk + 4u, cookie, sizeof(cookie));
    len = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, ce_chunk, sizeof(ce_chunk));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, now + 5u) == 0);
    CHECK(tailrtc_sctp_is_established(srv.sctp) == 1);
    sctp_ep_destroy(&srv);
}

void test_sctp_input_burst_across_loss(void)
{
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);
    uint32_t vtag;
    const uint32_t base = 0xffffff00u;
    handshake_synthetic_peer(srv.sctp, srv.wire, 0x1240u, base, 1000u, &vtag, NULL, 1);
    uint32_t credit = get_be32(srv.wire->pkts[0].data + 20);
    CHECK(credit >= 4096u);
    uint8_t pkt[128], mouse[10] = {1}, pen[24] = {9};
    unsigned pens = 0;
    /* Lose SSN 0. Send 500 mouse events and 120 ordered pen events in 500 ms. */
    for (unsigned i = 1; i <= 620; i++) {
        int ordered = i * 120 / 620 != pens;
        if (ordered) {
            put_be16(pen + 1, (uint16_t)++pens);
        }
        size_t len = build_data_pkt(pkt, sizeof(pkt), vtag, base + i,
                                    ordered ? 0 : 2, ordered ? (uint16_t)pens : 0, 53,
                                    ordered ? 3 : 7, ordered ? pen : mouse,
                                    ordered ? sizeof(pen) : sizeof(mouse));
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, 1010 + i * 500 / 620) == 0);
        CHECK(srv.ctx->msg_count == (int)(i - pens));
        CHECK(srv.wire->head == srv.wire->tail + 1);
        pkt_slot_t *ack = &srv.wire->pkts[srv.wire->tail++ % WIRE_CAP];
        CHECK(ack->len == 32 && ack->data[12] == 3);
        CHECK(get_be32(ack->data + 16) == base - 1);
        CHECK(get_be16(ack->data + 24) == 1);
        CHECK(get_be16(ack->data + 28) == 2 && get_be16(ack->data + 30) == i + 1);
        uint32_t remaining = get_be32(ack->data + 20);
        CHECK(remaining == credit - pens * sizeof(pen));
    }
    CHECK(pens == 120);
    put_be16(pen + 1, 0);
    size_t len = build_data_pkt(pkt, sizeof(pkt), vtag, base, 0, 0, 53, 3, pen, sizeof(pen));
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, 1511) == 0);
    CHECK(srv.ctx->msg_count == 621);
    CHECK(get_be16(srv.ctx->last_msg + 1) == 120);
    pkt_slot_t *ack = &srv.wire->pkts[srv.wire->tail++ % WIRE_CAP];
    CHECK(ack->len == 28 && get_be32(ack->data + 16) == base + 620);
    CHECK(get_be32(ack->data + 20) == credit && get_be16(ack->data + 24) == 0);
    sctp_ep_destroy(&srv);
}

void test_sctp_receive_credit_and_gap_limit(void)
{
    sctp_ep_t srv;
    sctp_ep_init(&srv, 0);
    uint32_t vtag;
    handshake_synthetic_peer(srv.sctp, srv.wire, 0x812u, 1, 1000, &vtag, NULL, 1);
    uint32_t credit = get_be32(srv.wire->pkts[0].data + 20);
    CHECK(credit >= 4096 && credit < UINT16_MAX);
    uint8_t pkt[64], payload = 1;
    /* Fill the advertised window with one-byte ordered messages behind SSN 0. */
    for (uint32_t i = 1; i <= credit; i++) {
        size_t len = build_data_pkt(pkt, sizeof(pkt), vtag, i + 1, 0, (uint16_t)i, 53, 3, &payload, 1);
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, 1010 + i) == 0);
        CHECK(srv.wire->head == srv.wire->tail + 1);
        pkt_slot_t *ack = &srv.wire->pkts[srv.wire->tail++ % WIRE_CAP];
        CHECK(ack->len == 32 && get_be32(ack->data + 20) == credit - i);
        CHECK(get_be16(ack->data + 28) == 2 && get_be16(ack->data + 30) == i + 1);
    }
    CHECK(srv.ctx->msg_count == 0);
    size_t len = build_data_pkt(pkt, sizeof(pkt), vtag, 1, 0, 0, 53, 3, &payload, 1);
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, 1011 + credit) == 0);
    CHECK(srv.ctx->msg_count == (int)credit + 1);
    pkt_slot_t *ack = &srv.wire->pkts[srv.wire->tail++ % WIRE_CAP];
    CHECK(ack->len == 28 && get_be32(ack->data + 20) == credit);

    /* Report the lowest gap blocks that fit, including a duplicate TSN. */
    for (uint32_t i = 1; i <= 320; i++) {
        len = build_data_pkt(pkt, sizeof(pkt), vtag, credit + 1 + 2 * i, 2, 0, 53, 7, &payload, 1);
        CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, 1012 + credit + i) == 0);
        srv.wire->tail = srv.wire->head;
    }
    CHECK(tailrtc_sctp_feed_packet(srv.sctp, pkt, len, 1333 + credit) == 0);
    CHECK(srv.ctx->msg_count == (int)credit + 321);
    ack = &srv.wire->pkts[srv.wire->tail++ % WIRE_CAP];
    uint16_t gaps = get_be16(ack->data + 24);
    CHECK(gaps > 32 && ack->len == 32u + 4u * gaps && ack->len <= 1200);
    CHECK(get_be16(ack->data + 26) == 1 && get_be32(ack->data + ack->len - 4) == credit + 641);
    for (unsigned i = 0; i < gaps; i++) {
        CHECK(get_be16(ack->data + 28 + 4 * i) == 2 * (i + 1));
        CHECK(get_be16(ack->data + 30 + 4 * i) == 2 * (i + 1));
    }
    sctp_ep_destroy(&srv);
}
