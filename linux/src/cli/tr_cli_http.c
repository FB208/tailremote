#include "cli/tr_cli.h"
#include "host/tr_host.h"
#include "tr_settings.h"
#include "tr_tailscale.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int64_t cli_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

int tr_cli_fail(const char *msg) {
    fprintf(stderr, "Error: %s\n", (msg && msg[0]) ? msg : "Operation failed.");
    return 1;
}

bool tr_cli_parse_int_strict(const char *s, int *out) {
    if (!s || !s[0]) return false;
    if (s[0] < '0' || s[0] > '9') return false;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || !end || *end != '\0' || v < 0 || v > INT_MAX) return false;
    if (out) *out = (int)v;
    return true;
}

uint16_t tr_cli_host_port(void) {
    const char *env = getenv("TAILREMOTE_HOST_PORT");
    int p = 0;
    if (env && env[0] && tr_cli_parse_int_strict(env, &p) && p > 0 && p <= 65535) {
        return (uint16_t)p;
    }
    return 7442;
}

tr_cli_http_err_t tr_cli_local_http(uint16_t port, const char *method, const char *path,
                                    const char *json_body, int timeout_ms,
                                    int *http_status_out, char **body_out, size_t *body_len_out) {
    if (http_status_out) *http_status_out = 0;
    if (body_out) *body_out = NULL;
    if (body_len_out) *body_len_out = 0;
    if (!method || !path) return TR_CLI_HTTP_ERROR;

    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return TR_CLI_HTTP_ERROR;

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        int e = errno;
        close(fd);
        return (e == ECONNREFUSED || e == ENOENT) ? TR_CLI_HTTP_NOT_RUNNING : TR_CLI_HTTP_ERROR;
    }

    int conn_timeout = timeout_ms < 500 ? timeout_ms : 500;
    if (conn_timeout <= 0) conn_timeout = 500;
    struct pollfd pfd = { .fd = fd, .events = POLLOUT, .revents = 0 };
    int pr = poll(&pfd, 1, conn_timeout);
    if (pr <= 0) {
        close(fd);
        return pr == 0 ? TR_CLI_HTTP_TIMEOUT : TR_CLI_HTTP_ERROR;
    }

    int so_err = 0;
    socklen_t so_len = sizeof(so_err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0) {
        close(fd);
        return TR_CLI_HTTP_ERROR;
    }
    if (so_err != 0) {
        close(fd);
        return (so_err == ECONNREFUSED || so_err == ENOENT)
                   ? TR_CLI_HTTP_NOT_RUNNING
                   : TR_CLI_HTTP_ERROR;
    }

    char local_key[TR_LOCAL_KEY_HEX_LEN + 1] = {0};
    char local_hdr[128] = {0};
    if (tr_settings_read_local_key(local_key, sizeof(local_key))) {
        snprintf(local_hdr, sizeof(local_hdr), "%s: %s\r\n", TR_LOCAL_KEY_HEADER, local_key);
    }

    bool need_origin = (strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0);
    size_t blen = json_body ? strlen(json_body) : 0;
    size_t req_cap = 512 + blen;
    char *req = (char *)malloc(req_cap);
    if (!req) {
        close(fd);
        return TR_CLI_HTTP_ERROR;
    }

    int rlen = 0;
    if (json_body) {
        rlen = snprintf(req, req_cap,
                        "%s %s HTTP/1.1\r\n"
                        "Host: 127.0.0.1:%u\r\n"
                        "Origin: http://127.0.0.1:%u\r\n"
                        "%s"
                        "Content-Type: application/json\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n%s",
                        method, path, (unsigned)port, (unsigned)port,
                        local_hdr, blen, json_body);
    } else if (need_origin) {
        rlen = snprintf(req, req_cap,
                        "%s %s HTTP/1.1\r\n"
                        "Host: 127.0.0.1:%u\r\n"
                        "Origin: http://127.0.0.1:%u\r\n"
                        "%s"
                        "Content-Length: 0\r\n"
                        "Connection: close\r\n\r\n",
                        method, path, (unsigned)port, (unsigned)port, local_hdr);
    } else {
        rlen = snprintf(req, req_cap,
                        "%s %s HTTP/1.1\r\n"
                        "Host: 127.0.0.1:%u\r\n"
                        "%s"
                        "Connection: close\r\n\r\n",
                        method, path, (unsigned)port, local_hdr);
    }

    if (rlen <= 0 || (size_t)rlen >= req_cap) {
        free(req);
        close(fd);
        return TR_CLI_HTTP_ERROR;
    }

    int64_t deadline = cli_now_ms() + (timeout_ms > 0 ? timeout_ms : 3000);
    size_t sent = 0;
    while (sent < (size_t)rlen) {
        int64_t rem = deadline - cli_now_ms();
        if (rem <= 0) {
            free(req);
            close(fd);
            return TR_CLI_HTTP_TIMEOUT;
        }
        pfd.events = POLLOUT;
        pr = poll(&pfd, 1, (int)rem);
        if (pr <= 0) {
            free(req);
            close(fd);
            return pr == 0 ? TR_CLI_HTTP_TIMEOUT : TR_CLI_HTTP_ERROR;
        }
        ssize_t n = send(fd, req + sent, (size_t)rlen - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            free(req);
            close(fd);
            return TR_CLI_HTTP_ERROR;
        }
        sent += (size_t)n;
    }
    free(req);

    const size_t cap = 65536;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        close(fd);
        return TR_CLI_HTTP_ERROR;
    }

    size_t total = 0;
    bool timed_out = false;
    while (total + 1 < cap) {
        int64_t rem = deadline - cli_now_ms();
        if (rem <= 0) {
            timed_out = true;
            break;
        }
        pfd.events = POLLIN;
        pr = poll(&pfd, 1, (int)rem);
        if (pr == 0) {
            timed_out = true;
            break;
        }
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        ssize_t n = recv(fd, buf + total, cap - 1 - total, 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            break;
        }
        if (n == 0) break;
        total += (size_t)n;
    }
    close(fd);
    buf[total] = '\0';

    if (timed_out) {
        free(buf);
        return TR_CLI_HTTP_TIMEOUT;
    }
    if (strncmp(buf, "HTTP/1.", 7) != 0) {
        free(buf);
        return TR_CLI_HTTP_ERROR;
    }
    const char *sp = strchr(buf, ' ');
    int status = sp ? atoi(sp + 1) : 0;
    const char *sep = strstr(buf, "\r\n\r\n");
    if (status <= 0 || !sep) {
        free(buf);
        return TR_CLI_HTTP_ERROR;
    }
    const char *body = sep + 4;
    size_t body_len = total - (size_t)(body - buf);

    if (http_status_out) *http_status_out = status;
    if (body_out) {
        char *copy = (char *)malloc(body_len + 1);
        if (!copy) {
            free(buf);
            return TR_CLI_HTTP_ERROR;
        }
        memcpy(copy, body, body_len);
        copy[body_len] = '\0';
        *body_out = copy;
    }
    if (body_len_out) *body_len_out = body_len;
    free(buf);
    return TR_CLI_HTTP_OK;
}

tr_jv_t *tr_cli_fetch_status(uint16_t port, tr_cli_http_err_t *err_out) {
    int status = 0;
    char *body = NULL;
    size_t body_len = 0;
    tr_cli_http_err_t err = tr_cli_local_http(port, "GET", "/api/status", NULL, 3000,
                                              &status, &body, &body_len);
    if (err_out) *err_out = err;
    if (err != TR_CLI_HTTP_OK || status != 200 || !body) {
        free(body);
        if (err == TR_CLI_HTTP_OK && err_out) *err_out = TR_CLI_HTTP_ERROR;
        return NULL;
    }
    tr_jv_t *root = tr_json_parse(body, body_len);
    free(body);
    if (!root || !tr_jv_is_obj(root)) {
        tr_json_free(root);
        if (err_out) *err_out = TR_CLI_HTTP_ERROR;
        return NULL;
    }
    return root;
}

bool tr_cli_extract_error(const char *body, size_t body_len, char *out, size_t cap) {
    if (out && cap > 0) out[0] = '\0';
    if (!body || body_len == 0 || !out || cap == 0) return false;
    tr_jv_t *root = tr_json_parse(body, body_len);
    bool found = false;
    if (tr_jv_is_obj(root)) {
        const char *err = tr_jv_str(tr_jv_get(root, "error"), NULL);
        if (err && err[0]) {
            snprintf(out, cap, "%s", err);
            found = true;
        }
    }
    tr_json_free(root);
    return found;
}

void tr_cli_print_direct_urls(uint16_t port, const char *token) {
    if (!token || !token[0]) return;
    char ips[8][64];
    size_t n = tr_tailscale_local_ipv4s(ips, 8);
    if (n == 0) return;
    printf("URLs:\n");
    for (size_t i = 0; i < n; ++i) {
        char url[256];
        tr_host_format_direct_share_url(ips[i], port, token, url, sizeof(url));
        printf("  - %s\n", url);
    }
}

void tr_cli_print_status_summary(const tr_jv_t *status) {
    if (!status) return;
    const char *url = tr_jv_str(tr_jv_get(status, "url"), "");
    const char *net_err = tr_jv_str(tr_jv_get(status, "networkError"), "");
    const tr_jv_t *direct = tr_jv_get(status, "direct");
    bool direct_enabled = tr_jv_bool(tr_jv_get(direct, "enabled"), false);
    int64_t direct_port = tr_jv_i64(tr_jv_get(direct, "port"), TR_DIRECT_DEFAULT_PORT);
    const char *direct_tok = tr_jv_str(tr_jv_get(direct, "token"), "");
    const tr_jv_t *displays = tr_jv_get(status, "displays");
    size_t disp_count = tr_jv_is_arr(displays) ? tr_jv_len(displays) : 0;

    printf("Status:     Running\n");
    printf("URL:        %s\n", url[0] ? url : "(unavailable)");
    if (direct_enabled) {
        printf("Direct:     enabled (port %lld)\n", (long long)direct_port);
        if (direct_tok[0]) {
            tr_cli_print_direct_urls((uint16_t)direct_port, direct_tok);
        }
    } else {
        printf("Direct:     disabled\n");
    }
    if (disp_count > 0) {
        printf("Displays:   %zu\n", disp_count);
    } else {
        printf("Displays:   none\n");
    }
    if (net_err[0]) {
        printf("NetworkError: %s\n", net_err);
    }
}
