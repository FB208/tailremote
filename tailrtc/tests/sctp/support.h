#pragma once
#include "tailrtc_internal.h"
#include "test_common.h"

#include <stdlib.h>
#include <string.h>

typedef struct pkt_slot_s {
    uint8_t data[1500];
    size_t len;
} pkt_slot_t;

#define WIRE_CAP 1024u

typedef struct wire_queue_s {
    pkt_slot_t pkts[WIRE_CAP];
    uint32_t head;
    uint32_t tail;
    int drop_every_n;
    int tx_counter;
    int dropped_count;
    int want_write_count;
} wire_queue_t;

typedef struct endpoint_ctx_s {
    wire_queue_t *tx_wire;
    int dc_open_count;
    char dc_label[64];
    uint16_t dc_stream_id;

    int msg_count;
    size_t last_msg_len;
    uint8_t last_msg[TAILRTC_SCTP_MAX_MSG_SIZE];
    const uint8_t *expected_80k;
    int saw_80k;
    int saw_80k_match;
    int saw_sentinel;
    int sentinel_after_80k;
    char ordered_log[16][16];
    int ordered_log_count;
} endpoint_ctx_t;

typedef struct sctp_ep_s {
    wire_queue_t *wire;
    endpoint_ctx_t *ctx;
    tailrtc_sctp_t *sctp;
} sctp_ep_t;

static inline int wire_send_cb(void *ctx, const uint8_t *buf, size_t len)
{
    endpoint_ctx_t *ep = (endpoint_ctx_t *)ctx;
    wire_queue_t *q = ep->tx_wire;
    if (q->want_write_count > 0) {
        q->want_write_count--;
        return 0; /* simulated DTLS WANT_WRITE / EAGAIN */
    }
    q->tx_counter++;
    if (q->drop_every_n > 0 && (q->tx_counter % q->drop_every_n) == 0) {
        q->dropped_count++;
        return (int)len; /* simulated network drop */
    }
    if ((q->head - q->tail) >= WIRE_CAP || len > sizeof(q->pkts[0].data)) {
        return -1;
    }
    pkt_slot_t *s = &q->pkts[q->head % WIRE_CAP];
    memcpy(s->data, buf, len);
    s->len = len;
    q->head++;
    return (int)len;
}

static inline void on_dc_open_cb(void *ctx, uint16_t stream_id, const char *label)
{
    endpoint_ctx_t *ep = (endpoint_ctx_t *)ctx;
    ep->dc_open_count++;
    ep->dc_stream_id = stream_id;
    size_t n = strlen(label);
    if (n >= sizeof(ep->dc_label)) n = sizeof(ep->dc_label) - 1u;
    memcpy(ep->dc_label, label, n);
    ep->dc_label[n] = '\0';
}

static inline void on_dc_msg_cb(void *ctx, uint16_t stream_id, uint32_t ppid,
                         const uint8_t *data, size_t len)
{
    (void)stream_id;
    (void)ppid;
    endpoint_ctx_t *ep = (endpoint_ctx_t *)ctx;
    ep->msg_count++;
    ep->last_msg_len = len;
    if (len <= sizeof(ep->last_msg) && len > 0) {
        memcpy(ep->last_msg, data, len);
    }
    if (ep->ordered_log_count < 16 && len < sizeof(ep->ordered_log[0])) {
        memcpy(ep->ordered_log[ep->ordered_log_count], data, len);
        ep->ordered_log[ep->ordered_log_count][len] = '\0';
        ep->ordered_log_count++;
    }
    if (len == 81920u) {
        ep->saw_80k = 1;
        if (ep->expected_80k && memcmp(data, ep->expected_80k, 81920u) == 0) {
            ep->saw_80k_match = 1;
        }
    } else if (len == 14u && memcmp(data, "ORDER_SENTINEL", 14) == 0) {
        ep->saw_sentinel = 1;
        if (ep->saw_80k) {
            ep->sentinel_after_80k = 1;
        }
    }
}

static inline void sctp_ep_init(sctp_ep_t *ep, int is_client)
{
    ep->wire = (wire_queue_t *)calloc(1, sizeof(*ep->wire));
    ep->ctx = (endpoint_ctx_t *)calloc(1, sizeof(*ep->ctx));
    CHECK(ep->wire != NULL && ep->ctx != NULL);
    ep->ctx->tx_wire = ep->wire;

    tailrtc_sctp_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.local_port = 5000;
    cfg.remote_port = 5000;
    cfg.is_client = is_client;
    cfg.cb_ctx = ep->ctx;
    cfg.send_cb = wire_send_cb;
    cfg.on_dc_open = on_dc_open_cb;
    cfg.on_dc_message = on_dc_msg_cb;

    ep->sctp = tailrtc_sctp_create(&cfg);
    CHECK(ep->sctp != NULL);
}

static inline void sctp_ep_destroy(sctp_ep_t *ep)
{
    tailrtc_sctp_destroy(ep->sctp);
    free(ep->wire);
    free(ep->ctx);
}

static inline void pump_wires(tailrtc_sctp_t *a, wire_queue_t *a_to_b,
                       tailrtc_sctp_t *b, wire_queue_t *b_to_a,
                       uint64_t *now_ms, int steps)
{
    for (int s = 0; s < steps; s++) {
        int progressed = 0;
        while (a_to_b->tail != a_to_b->head) {
            pkt_slot_t *p = &a_to_b->pkts[a_to_b->tail % WIRE_CAP];
            a_to_b->tail++;
            CHECK(tailrtc_sctp_feed_packet(b, p->data, p->len, *now_ms) == 0);
            progressed = 1;
        }
        while (b_to_a->tail != b_to_a->head) {
            pkt_slot_t *p = &b_to_a->pkts[b_to_a->tail % WIRE_CAP];
            b_to_a->tail++;
            CHECK(tailrtc_sctp_feed_packet(a, p->data, p->len, *now_ms) == 0);
            progressed = 1;
        }
        if (!progressed) {
            *now_ms += 25ULL;
        }
        tailrtc_sctp_tick(a, *now_ms);
        tailrtc_sctp_tick(b, *now_ms);
    }
}

static inline void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)((v >> 8) & 0xFFu);
    p[1] = (uint8_t)(v & 0xFFu);
}

static inline void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static inline uint16_t get_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           (uint32_t)p[3];
}

static inline size_t build_raw_sctp_pkt(uint8_t *out, size_t cap, uint32_t vtag,
                                 const uint8_t *chunk, size_t chunk_len)
{
    CHECK(12u + chunk_len <= cap);
    put_be16(out + 0u, 5000u);
    put_be16(out + 2u, 5000u);
    put_be32(out + 4u, vtag);
    memset(out + 8u, 0, 4u);
    memcpy(out + 12u, chunk, chunk_len);
    size_t total = 12u + chunk_len;
    uint32_t crc = tailrtc_crc32c(out, total);
    out[8]  = (uint8_t)(crc & 0xFFu);
    out[9]  = (uint8_t)((crc >> 8) & 0xFFu);
    out[10] = (uint8_t)((crc >> 16) & 0xFFu);
    out[11] = (uint8_t)((crc >> 24) & 0xFFu);
    return total;
}

static inline size_t build_data_pkt(uint8_t *out, size_t cap, uint32_t vtag,
                             uint32_t tsn, uint16_t stream_id, uint16_t stream_seq,
                             uint32_t ppid, uint8_t flags,
                             const uint8_t *payload, size_t payload_len)
{
    uint8_t chunk[16 + 256];
    size_t clen = 16u + payload_len;
    size_t padded = (clen + 3u) & ~3u;
    CHECK(padded <= sizeof(chunk));
    memset(chunk, 0, padded);
    chunk[0] = 0u; /* DATA */
    chunk[1] = flags;
    put_be16(chunk + 2u, (uint16_t)clen);
    put_be32(chunk + 4u, tsn);
    put_be16(chunk + 8u, stream_id);
    put_be16(chunk + 10u, stream_seq);
    put_be32(chunk + 12u, ppid);
    if (payload_len > 0) {
        memcpy(chunk + 16u, payload, payload_len);
    }
    return build_raw_sctp_pkt(out, cap, vtag, chunk, padded);
}

/* Performs a synthetic INIT -> INIT-ACK -> COOKIE-ECHO handshake with a caller-chosen
 * peer_init_tsn, returning the server's verification tag and cookie. */
static inline void handshake_synthetic_peer(tailrtc_sctp_t *server, wire_queue_t *s_to_c,
                                     uint32_t peer_vtag, uint32_t peer_init_tsn,
                                     uint64_t now_ms, uint32_t *out_server_vtag,
                                     uint8_t out_cookie[48], int complete_handshake)
{
    uint8_t init_chunk[20];
    memset(init_chunk, 0, sizeof(init_chunk));
    init_chunk[0] = 1u; /* INIT */
    put_be16(init_chunk + 2u, 20u);
    put_be32(init_chunk + 4u, peer_vtag);
    put_be32(init_chunk + 8u, 262144u);
    put_be16(init_chunk + 12u, 64u);
    put_be16(init_chunk + 14u, 64u);
    put_be32(init_chunk + 16u, peer_init_tsn);

    uint8_t pkt[256];
    size_t plen = build_raw_sctp_pkt(pkt, sizeof(pkt), 0u, init_chunk, sizeof(init_chunk));
    CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms) == 0);
    CHECK(s_to_c->head - s_to_c->tail == 1u);

    pkt_slot_t *ack = &s_to_c->pkts[s_to_c->tail % WIRE_CAP];
    s_to_c->tail++;
    CHECK(ack->len >= 12u + 24u + 48u);
    CHECK(ack->data[12] == 2u); /* INIT-ACK */
    uint32_t srv_vtag = get_be32(ack->data + 12u + 4u);
    CHECK(srv_vtag != 0u);
    if (out_server_vtag) {
        *out_server_vtag = srv_vtag;
    }
    if (out_cookie) {
        memcpy(out_cookie, ack->data + 12u + 24u, 48u);
    }

    if (complete_handshake) {
        uint8_t ce_chunk[4 + 48];
        ce_chunk[0] = 10u; /* COOKIE-ECHO */
        ce_chunk[1] = 0u;
        put_be16(ce_chunk + 2u, (uint16_t)sizeof(ce_chunk));
        memcpy(ce_chunk + 4u, ack->data + 12u + 24u, 48u);
        plen = build_raw_sctp_pkt(pkt, sizeof(pkt), srv_vtag, ce_chunk, sizeof(ce_chunk));
        CHECK(tailrtc_sctp_feed_packet(server, pkt, plen, now_ms + 5ULL) == 0);
        CHECK(tailrtc_sctp_is_established(server) == 1);
        /* Drain COOKIE-ACK */
        s_to_c->tail = s_to_c->head;
    }
}

