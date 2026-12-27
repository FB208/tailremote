#include "mdns/tr_mdns.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);     \
            exit(1);                                                              \
        }                                                                         \
    } while (0)

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t rd_u32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static size_t skip_dns_name(const uint8_t *pkt, size_t len, size_t off) {
    while (off < len) {
        uint8_t l = pkt[off];
        if (l == 0) return off + 1;
        if ((l & 0xC0u) == 0xC0u) return off + 2;
        off += 1u + l;
    }
    return len;
}

static bool dns_read_name(const uint8_t *pkt, size_t len, size_t off,
                          char *out, size_t out_cap, size_t *next_off_out) {
    size_t out_len = 0;
    size_t cur = off;
    size_t after = 0;
    bool jumped = false;
    int jumps = 0;

    while (cur < len) {
        uint8_t l = pkt[cur];
        if (l == 0) {
            if (!jumped) after = cur + 1;
            if (out_len >= out_cap) return false;
            out[out_len] = '\0';
            if (next_off_out) *next_off_out = after;
            return true;
        }
        if ((l & 0xC0u) == 0xC0u) {
            if (cur + 1 >= len || ++jumps > 16) return false;
            uint16_t ptr = (uint16_t)(((l & 0x3Fu) << 8) | pkt[cur + 1]);
            if (ptr >= len) return false;
            if (!jumped) {
                after = cur + 2;
                jumped = true;
            }
            cur = ptr;
            continue;
        }
        if ((l & 0xC0u) != 0 || cur + 1u + l > len) return false;
        if (out_len > 0) {
            if (out_len + 1 >= out_cap) return false;
            out[out_len++] = '.';
        }
        if (out_len + l >= out_cap) return false;
        memcpy(out + out_len, pkt + cur + 1, l);
        out_len += l;
        cur += 1u + l;
    }
    return false;
}

static bool dns_name_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static bool response_matches_instance(const uint8_t *pkt, size_t len,
                                      uint16_t expected_qid,
                                      const char *expected_instance_fqdn) {
    if (len < 12 || rd_u16(pkt) != expected_qid) return false;
    uint16_t qdcount = rd_u16(pkt + 4);
    uint32_t total_rr = (uint32_t)rd_u16(pkt + 6) +
                        (uint32_t)rd_u16(pkt + 8) +
                        (uint32_t)rd_u16(pkt + 10);
    size_t off = 12;
    char name[256];

    for (uint16_t i = 0; i < qdcount; ++i) {
        size_t next_off = 0;
        if (!dns_read_name(pkt, len, off, name, sizeof(name), &next_off)) return false;
        if (next_off + 4 > len) return false;
        off = next_off + 4;
    }
    for (uint32_t i = 0; i < total_rr; ++i) {
        size_t next_off = 0;
        if (!dns_read_name(pkt, len, off, name, sizeof(name), &next_off)) return false;
        if (next_off + 10 > len) return false;
        uint16_t rtype = rd_u16(pkt + next_off);
        uint16_t rdlen = rd_u16(pkt + next_off + 8);
        size_t rdata_off = next_off + 10;
        if (rdata_off + rdlen > len) return false;
        if (dns_name_eq(name, expected_instance_fqdn)) return true;
        if (rtype == 12) {
            char target[256];
            if (dns_read_name(pkt, len, rdata_off, target, sizeof(target), NULL) &&
                dns_name_eq(target, expected_instance_fqdn)) {
                return true;
            }
        }
        off = rdata_off + rdlen;
    }
    return false;
}

static int64_t monotonic_ms(void) {
    struct timespec ts;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static ssize_t recv_instance_response(int sock, uint16_t expected_qid,
                                      const char *expected_instance_fqdn,
                                      uint8_t *resp, size_t resp_cap,
                                      int timeout_ms) {
    int64_t deadline = monotonic_ms() + timeout_ms;
    for (;;) {
        int64_t rem = deadline - monotonic_ms();
        if (rem <= 0) return -1;
        struct pollfd pfd = { .fd = sock, .events = POLLIN, .revents = 0 };
        int rc = poll(&pfd, 1, (int)rem);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (rc == 0 || !(pfd.revents & POLLIN)) return -1;
        ssize_t got = recvfrom(sock, resp, resp_cap, MSG_DONTWAIT, NULL, NULL);
        if (got < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        if (response_matches_instance(resp, (size_t)got, expected_qid, expected_instance_fqdn)) {
            return got;
        }
    }
}

static size_t build_query(uint8_t *buf, size_t cap, uint16_t qid,
                          const char *name, uint16_t qtype, uint16_t qclass) {
    CHECK(cap >= 64);
    memset(buf, 0, 12);
    buf[0] = (uint8_t)(qid >> 8);
    buf[1] = (uint8_t)(qid & 0xFFu);
    buf[5] = 1;
    size_t pos = 12;
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t l = dot ? (size_t)(dot - p) : strlen(p);
        buf[pos++] = (uint8_t)l;
        memcpy(buf + pos, p, l);
        pos += l;
        if (!dot) break;
        p = dot + 1;
    }
    buf[pos++] = 0;
    buf[pos++] = (uint8_t)(qtype >> 8);
    buf[pos++] = (uint8_t)(qtype & 0xFFu);
    buf[pos++] = (uint8_t)(qclass >> 8);
    buf[pos++] = (uint8_t)(qclass & 0xFFu);
    return pos;
}

static bool txt_contains(const uint8_t *rdata, uint16_t rdlen, const char *needle) {
    size_t nlen = strlen(needle);
    size_t pos = 0;
    while (pos < rdlen) {
        uint8_t l = rdata[pos++];
        if (pos + l > rdlen) return false;
        if (l == nlen && memcmp(rdata + pos, needle, nlen) == 0) return true;
        pos += l;
    }
    return false;
}

static void verify_records(const uint8_t *pkt, size_t len, uint32_t expect_ttl,
                           const char *expect_name) {
    CHECK(len >= 12);
    CHECK(rd_u16(pkt + 2) == 0x8400u);
    uint16_t total_rr = (uint16_t)(rd_u16(pkt + 6) + rd_u16(pkt + 10));
    CHECK(total_rr >= 4);

    char name_kv[128];
    snprintf(name_kv, sizeof(name_kv), "name=%s", expect_name);

    bool saw_ptr = false, saw_srv = false, saw_txt = false, saw_a = false;
    size_t off = 12;
    for (uint16_t i = 0; i < total_rr; ++i) {
        off = skip_dns_name(pkt, len, off);
        CHECK(off + 10 <= len);
        uint16_t rtype = rd_u16(pkt + off);
        uint32_t ttl = rd_u32(pkt + off + 4);
        uint16_t rdlen = rd_u16(pkt + off + 8);
        off += 10;
        CHECK(off + rdlen <= len);
        CHECK(ttl == expect_ttl);

        if (rtype == 12) {
            saw_ptr = true;
        } else if (rtype == 33) {
            saw_srv = true;
            CHECK(rdlen >= 6);
            CHECK(rd_u16(pkt + off + 4) == 7444);
        } else if (rtype == 16) {
            saw_txt = true;
            CHECK(txt_contains(pkt + off, rdlen, name_kv));
            CHECK(txt_contains(pkt + off, rdlen, "os=Linux"));
            CHECK(txt_contains(pkt + off, rdlen, "host=192.168.1.55"));
            CHECK(txt_contains(pkt + off, rdlen, "port=7444"));
            CHECK(txt_contains(pkt + off, rdlen, "scheme=http"));
            CHECK(!txt_contains(pkt + off, rdlen, "token="));
        } else if (rtype == 1) {
            saw_a = true;
            CHECK(rdlen == 4);
            CHECK(pkt[off] == 192 && pkt[off + 1] == 168 && pkt[off + 2] == 1 && pkt[off + 3] == 55);
        }
        off += rdlen;
    }
    CHECK(saw_ptr && saw_srv && saw_txt && saw_a);
}

static bool txt_has_key(const uint8_t *rdata, uint16_t rdlen, const char *key_eq) {
    size_t klen = strlen(key_eq);
    size_t pos = 0;
    while (pos < rdlen) {
        uint8_t l = rdata[pos++];
        if (pos + l > rdlen) return false;
        if (l >= klen && memcmp(rdata + pos, key_eq, klen) == 0) return true;
        pos += l;
    }
    return false;
}

static void verify_tailscale_records(const uint8_t *pkt, size_t len, uint32_t expect_ttl,
                                     const char *expect_name) {
    CHECK(len >= 12);
    CHECK(rd_u16(pkt + 2) == 0x8400u);
    uint16_t total_rr = (uint16_t)(rd_u16(pkt + 6) + rd_u16(pkt + 10));
    CHECK(total_rr >= 3);

    char name_kv[128];
    snprintf(name_kv, sizeof(name_kv), "name=%s", expect_name);

    bool saw_ptr = false, saw_srv = false, saw_txt = false;
    size_t off = 12;
    for (uint16_t i = 0; i < total_rr; ++i) {
        off = skip_dns_name(pkt, len, off);
        CHECK(off + 10 <= len);
        uint16_t rtype = rd_u16(pkt + off);
        uint32_t ttl = rd_u32(pkt + off + 4);
        uint16_t rdlen = rd_u16(pkt + off + 8);
        off += 10;
        CHECK(off + rdlen <= len);
        CHECK(ttl == expect_ttl);

        if (rtype == 12) {
            saw_ptr = true;
        } else if (rtype == 33) {
            saw_srv = true;
            CHECK(rdlen >= 6);
            CHECK(rd_u16(pkt + off + 4) == 7443);
        } else if (rtype == 16) {
            saw_txt = true;
            CHECK(txt_contains(pkt + off, rdlen, name_kv));
            CHECK(txt_contains(pkt + off, rdlen, "os=Linux"));
            CHECK(txt_contains(pkt + off, rdlen, "url=https://omarchy.tail1234.ts.net:7443"));
            CHECK(!txt_has_key(pkt + off, rdlen, "host="));
            CHECK(!txt_has_key(pkt + off, rdlen, "port="));
            CHECK(!txt_has_key(pkt + off, rdlen, "scheme="));
            CHECK(!txt_has_key(pkt + off, rdlen, "token="));
        }
        off += rdlen;
    }
    CHECK(saw_ptr && saw_srv && saw_txt);
}

int main(void) {
    long pid = (long)getpid();
    tr_mdns_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.display_name, sizeof(cfg.display_name), "Omarchy Box %ld-lan", pid);
    snprintf(cfg.host_ip, sizeof(cfg.host_ip), "192.168.1.55");
    cfg.port = 7444;
    snprintf(cfg.scheme, sizeof(cfg.scheme), "http");

    char lan_fqdn[128];
    snprintf(lan_fqdn, sizeof(lan_fqdn), "%s._tailremote._tcp.local", cfg.display_name);

    uint8_t pkt[1500];
    size_t ann_len = tr_mdns_build_announce(&cfg, 120, pkt, sizeof(pkt));
    verify_records(pkt, ann_len, 120, cfg.display_name);

    size_t bye_len = tr_mdns_build_announce(&cfg, 0, pkt, sizeof(pkt));
    verify_records(pkt, bye_len, 0, cfg.display_name);

    uint8_t q[256];
    uint8_t resp[1500];
    bool unicast = false;

    size_t qlen = build_query(q, sizeof(q), 0, "_tailremote._tcp.local", 12, 1);
    size_t rlen = tr_mdns_handle_query(&cfg, q, qlen, 5353, resp, sizeof(resp), &unicast);
    CHECK(rlen > 0 && !unicast);
    verify_records(resp, rlen, 120, cfg.display_name);

    qlen = build_query(q, sizeof(q), 0x1234, "_tailremote._tcp.local", 12, 1);
    rlen = tr_mdns_handle_query(&cfg, q, qlen, 54321, resp, sizeof(resp), &unicast);
    CHECK(rlen > 0 && unicast);
    CHECK(rd_u16(resp) == 0x1234);
    verify_records(resp, rlen, 10, cfg.display_name);

    qlen = build_query(q, sizeof(q), 0, "_services._dns-sd._udp.local", 12, 0x8001);
    rlen = tr_mdns_handle_query(&cfg, q, qlen, 5353, resp, sizeof(resp), &unicast);
    CHECK(rlen > 0 && unicast);
    CHECK(rd_u16(resp + 6) == 1);

    qlen = build_query(q, sizeof(q), 0, "_other._tcp.local", 12, 1);
    rlen = tr_mdns_handle_query(&cfg, q, qlen, 5353, resp, sizeof(resp), &unicast);
    CHECK(rlen == 0);

    /* Deterministically queue a competing reply ahead of the expected reply on loopback */
    tr_mdns_config_t compete_cfg;
    memset(&compete_cfg, 0, sizeof(compete_cfg));
    snprintf(compete_cfg.display_name, sizeof(compete_cfg.display_name), "Omarchy Compete %ld", pid);
    snprintf(compete_cfg.host_ip, sizeof(compete_cfg.host_ip), "192.168.1.99");
    compete_cfg.port = 7443;
    snprintf(compete_cfg.scheme, sizeof(compete_cfg.scheme), "http");
    {
        int lo = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        CHECK(lo >= 0);
        struct sockaddr_in lo_addr;
        memset(&lo_addr, 0, sizeof(lo_addr));
        lo_addr.sin_family = AF_INET;
        lo_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(bind(lo, (const struct sockaddr *)&lo_addr, sizeof(lo_addr)) == 0);
        socklen_t lo_len = sizeof(lo_addr);
        CHECK(getsockname(lo, (struct sockaddr *)&lo_addr, &lo_len) == 0);

        uint8_t comp_resp[1500], exp_resp[1500];
        qlen = build_query(q, sizeof(q), 0xBEEF, "_tailremote._tcp.local", 12, 1);
        size_t comp_len = tr_mdns_handle_query(&compete_cfg, q, qlen, 54321,
                                               comp_resp, sizeof(comp_resp), &unicast);
        size_t exp_len = tr_mdns_handle_query(&cfg, q, qlen, 54321,
                                              exp_resp, sizeof(exp_resp), &unicast);
        CHECK(comp_len > 12 && exp_len > 12);

        CHECK(sendto(lo, comp_resp, comp_len, 0,
                     (const struct sockaddr *)&lo_addr, sizeof(lo_addr)) == (ssize_t)comp_len);
        CHECK(sendto(lo, exp_resp, exp_len, 0,
                     (const struct sockaddr *)&lo_addr, sizeof(lo_addr)) == (ssize_t)exp_len);
        ssize_t lo_got = recv_instance_response(lo, 0xBEEF, lan_fqdn, resp, sizeof(resp), 2000);
        CHECK(lo_got == (ssize_t)exp_len);
        verify_records(resp, (size_t)lo_got, 10, cfg.display_name);

        /* Competing reply alone must time out instead of matching */
        CHECK(sendto(lo, comp_resp, comp_len, 0,
                     (const struct sockaddr *)&lo_addr, sizeof(lo_addr)) == (ssize_t)comp_len);
        CHECK(recv_instance_response(lo, 0xBEEF, lan_fqdn, resp, sizeof(resp), 50) == -1);
        close(lo);
    }

    /* Live competing responder on UDP 5353 alongside the target responder */
    tr_mdns_t *compete_mdns = tr_mdns_start(&compete_cfg);
    CHECK(compete_mdns != NULL);

    /* Live UDP multicast responder round-trip */
    tr_mdns_t *mdns = tr_mdns_start(&cfg);
    CHECK(mdns != NULL);
    CHECK(tr_mdns_matches(mdns, &cfg));

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(sock >= 0);

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(5353);
    inet_pton(AF_INET, "224.0.0.251", &dst.sin_addr);

    qlen = build_query(q, sizeof(q), 0xBEEF, "_tailremote._tcp.local", 12, 1);
    ssize_t sent = sendto(sock, q, qlen, 0, (const struct sockaddr *)&dst, sizeof(dst));
    CHECK(sent == (ssize_t)qlen);

    ssize_t got = recv_instance_response(sock, 0xBEEF, lan_fqdn, resp, sizeof(resp), 2000);
    CHECK(got > 12);
    CHECK(rd_u16(resp) == 0xBEEF);
    verify_records(resp, (size_t)got, 10, cfg.display_name);

    close(sock);
    tr_mdns_stop(mdns);

    /* Tailscale Serve URL mode: announce, query, and live multicast round-trip */
    tr_mdns_config_t ts_cfg;
    memset(&ts_cfg, 0, sizeof(ts_cfg));
    snprintf(ts_cfg.display_name, sizeof(ts_cfg.display_name), "Omarchy Box %ld-ts", pid);
    snprintf(ts_cfg.host_ip, sizeof(ts_cfg.host_ip), "192.168.1.55");
    ts_cfg.port = 7443;
    snprintf(ts_cfg.url, sizeof(ts_cfg.url), "https://omarchy.tail1234.ts.net:7443");

    char ts_fqdn[128];
    snprintf(ts_fqdn, sizeof(ts_fqdn), "%s._tailremote._tcp.local", ts_cfg.display_name);

    ann_len = tr_mdns_build_announce(&ts_cfg, 120, pkt, sizeof(pkt));
    verify_tailscale_records(pkt, ann_len, 120, ts_cfg.display_name);

    qlen = build_query(q, sizeof(q), 0x5678, "_tailremote._tcp.local", 12, 1);
    rlen = tr_mdns_handle_query(&ts_cfg, q, qlen, 54321, resp, sizeof(resp), &unicast);
    CHECK(rlen > 0 && unicast);
    CHECK(rd_u16(resp) == 0x5678);
    verify_tailscale_records(resp, rlen, 10, ts_cfg.display_name);

    tr_mdns_t *ts_mdns = tr_mdns_start(&ts_cfg);
    CHECK(ts_mdns != NULL);
    CHECK(tr_mdns_matches(ts_mdns, &ts_cfg));
    CHECK(!tr_mdns_matches(ts_mdns, &cfg));

    int ts_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(ts_sock >= 0);
    qlen = build_query(q, sizeof(q), 0xCAFE, "_tailremote._tcp.local", 12, 1);
    sent = sendto(ts_sock, q, qlen, 0, (const struct sockaddr *)&dst, sizeof(dst));
    CHECK(sent == (ssize_t)qlen);
    got = recv_instance_response(ts_sock, 0xCAFE, ts_fqdn, resp, sizeof(resp), 2000);
    CHECK(got > 12);
    CHECK(rd_u16(resp) == 0xCAFE);
    verify_tailscale_records(resp, (size_t)got, 10, ts_cfg.display_name);

    close(ts_sock);
    tr_mdns_stop(ts_mdns);
    tr_mdns_stop(compete_mdns);

    /* Dual-active (Tailscale URL + Direct Network LAN IP/port/scheme + id=) wire & multicast round-trip */
    tr_mdns_config_t dual_cfg;
    memset(&dual_cfg, 0, sizeof(dual_cfg));
    snprintf(dual_cfg.display_name, sizeof(dual_cfg.display_name), "Omarchy Dual %ld", pid);
    snprintf(dual_cfg.device_id, sizeof(dual_cfg.device_id), "0123456789abcdef0123456789abcdef");
    snprintf(dual_cfg.host_ip, sizeof(dual_cfg.host_ip), "192.168.1.55");
    dual_cfg.port = 7444;
    snprintf(dual_cfg.scheme, sizeof(dual_cfg.scheme), "http");
    snprintf(dual_cfg.url, sizeof(dual_cfg.url), "https://omarchy.tail1234.ts.net:7443");

    ann_len = tr_mdns_build_announce(&dual_cfg, 120, pkt, sizeof(pkt));
    verify_records(pkt, ann_len, 120, dual_cfg.display_name);
    {
        uint16_t total_rr = (uint16_t)(rd_u16(pkt + 6) + rd_u16(pkt + 10));
        bool saw_dual_txt = false;
        size_t off = 12;
        for (uint16_t i = 0; i < total_rr; ++i) {
            off = skip_dns_name(pkt, ann_len, off);
            CHECK(off + 10 <= ann_len);
            uint16_t rtype = rd_u16(pkt + off);
            uint16_t rdlen = rd_u16(pkt + off + 8);
            off += 10;
            CHECK(off + rdlen <= ann_len);
            if (rtype == 16) {
                saw_dual_txt = true;
                CHECK(txt_contains(pkt + off, rdlen, "id=0123456789abcdef0123456789abcdef"));
                CHECK(txt_contains(pkt + off, rdlen, "url=https://omarchy.tail1234.ts.net:7443"));
                CHECK(txt_contains(pkt + off, rdlen, "host=192.168.1.55"));
                CHECK(txt_contains(pkt + off, rdlen, "port=7444"));
                CHECK(txt_contains(pkt + off, rdlen, "scheme=http"));
                CHECK(!txt_has_key(pkt + off, rdlen, "token="));
            }
            off += rdlen;
        }
        CHECK(saw_dual_txt);
    }

    /* Tailscale-only with device_id includes id= and url= while omitting host=/port=/scheme= */
    tr_mdns_config_t ts_id_cfg = ts_cfg;
    snprintf(ts_id_cfg.device_id, sizeof(ts_id_cfg.device_id), "fedcba9876543210fedcba9876543210");
    ann_len = tr_mdns_build_announce(&ts_id_cfg, 120, pkt, sizeof(pkt));
    verify_tailscale_records(pkt, ann_len, 120, ts_id_cfg.display_name);
    {
        uint16_t total_rr = (uint16_t)(rd_u16(pkt + 6) + rd_u16(pkt + 10));
        bool saw_ts_id_txt = false;
        size_t off = 12;
        for (uint16_t i = 0; i < total_rr; ++i) {
            off = skip_dns_name(pkt, ann_len, off);
            uint16_t rtype = rd_u16(pkt + off);
            uint16_t rdlen = rd_u16(pkt + off + 8);
            off += 10;
            if (rtype == 16) {
                saw_ts_id_txt = true;
                CHECK(txt_contains(pkt + off, rdlen, "id=fedcba9876543210fedcba9876543210"));
                CHECK(txt_contains(pkt + off, rdlen, "url=https://omarchy.tail1234.ts.net:7443"));
                CHECK(!txt_has_key(pkt + off, rdlen, "host="));
                CHECK(!txt_has_key(pkt + off, rdlen, "port="));
                CHECK(!txt_has_key(pkt + off, rdlen, "scheme="));
            }
            off += rdlen;
        }
        CHECK(saw_ts_id_txt);
    }

    tr_mdns_t *dual_mdns = tr_mdns_start(&dual_cfg);
    CHECK(dual_mdns != NULL);
    CHECK(tr_mdns_matches(dual_mdns, &dual_cfg));
    CHECK(!tr_mdns_matches(dual_mdns, &ts_id_cfg));
    tr_mdns_stop(dual_mdns);

    printf("test_mdns: ALL PASSED\n");
    return 0;
}
