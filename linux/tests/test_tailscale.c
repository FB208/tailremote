#include "tr_tailscale.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern int tr_tailscale_query_with_bin(const char *ts_bin, tr_ts_status_t *out, uint16_t https_port);
extern int tr_tailscale_serve_start_with_bin(const char *ts_bin, uint16_t local_port,
                                             uint16_t https_port, char *err_out, size_t err_cap);

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

static int write_script(const char *dir, const char *name, const char *body, char *out_path, size_t cap) {
    int n = snprintf(out_path, cap, "%s/%s", dir, name);
    if (n <= 0 || (size_t)n >= cap) return -1;
    FILE *f = fopen(out_path, "w");
    if (!f) return -1;
    if (fputs(body, f) == EOF) {
        fclose(f);
        return -1;
    }
    if (fclose(f) != 0) return -1;
    return chmod(out_path, 0700);
}

static int test_large_tailnet(const char *dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/ts_large.sh", dir);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    CHECK(fputs("#!/bin/sh\ncat <<'EOF'\n{\"BackendState\":\"Running\",\"Peer\":{", f) >= 0);
    char padding[4097];
    memset(padding, 'x', sizeof(padding) - 1);
    padding[sizeof(padding) - 1] = '\0';
    for (int i = 0; i < 600; ++i) {
        bool desktop = i == 254;
        bool mobile = i == 580;
        const char *domain = (desktop || mobile || i % 2) ? "tailnet.ts.net" : "mullvad.ts.net";
        CHECK(fprintf(f,
            "%s\"peer%d\":{\"ID\":\"p%d\",\"HostName\":\"peer%d\","
            "\"DNSName\":\"peer%d.%s.\",\"OS\":\"%s\",\"Online\":true,"
            "\"TailscaleIPs\":[\"100.64.%d.%d\",\"fd7a:115c:a1e0::%x\"],"
            "\"Tags\":[%s],\"CurAddr\":\"%s\",\"Relay\":\"fra\",\"Padding\":\"%s\"}",
            i ? "," : "", i, i, i, i, domain, mobile ? "ios" : "linux",
            i / 256, i % 256, i + 1,
            (!desktop && !mobile && i % 2) ? "\"tag:mullvad-exit-node\"" : "",
            desktop ? "192.168.1.5:41641" : "", padding) > 0);
    }
    CHECK(fputs("}}\nEOF\n", f) >= 0);
    CHECK(ftell(f) > 2 * 1024 * 1024);
    CHECK(fclose(f) == 0);
    CHECK(chmod(path, 0700) == 0);
    tr_ts_status_t st = {0}, snapshot = {0};
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == 0);
    CHECK(st.peer_count == 600);
    CHECK(strcmp(st.peers[254].id, "p254") == 0);
    CHECK(!st.peers[254].mullvad_exit_node);
    CHECK(strcmp(st.peers[580].os, "ios") == 0);
    CHECK(!st.peers[580].mullvad_exit_node);
    for (size_t i = 0; i < st.peer_count; ++i)
        CHECK(st.peers[i].mullvad_exit_node == (i != 254 && i != 580));
    char network_path[96];
    CHECK(tr_tailscale_peer_network_path(&st, "100.64.0.254", network_path, sizeof(network_path)));
    CHECK(strcmp(network_path, "direct") == 0);
    CHECK(tr_tailscale_peer_network_path(&st, "100.64.2.68", network_path, sizeof(network_path)));
    CHECK(strcmp(network_path, "relay:fra") == 0);
    CHECK(tr_ts_status_copy(&snapshot, &st));
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == 0);
    tr_ts_status_free(&st);
    CHECK(tr_tailscale_peer_network_path(&snapshot, "fd7a:115c:a1e0::245", network_path, sizeof(network_path)));
    CHECK(strcmp(network_path, "relay:fra") == 0);
    tr_ts_status_free(&snapshot);
    tr_ts_status_free(&snapshot);
    CHECK(st.peers == NULL && st.peer_count == 0);
    unlink(path);
    return 0;
}

int main(void) {
    char tmpdir[] = "/tmp/tr-tailscale-test-XXXXXX";
    if (!mkdtemp(tmpdir)) {
        perror("mkdtemp");
        return 1;
    }

    CHECK(test_large_tailnet(tmpdir) == 0);
    char path[512];

    /* 1. Valid status JSON on stdout + version warning on stderr, exit 0 */
    const char *ok_warn_script =
        "#!/bin/sh\n"
        "echo 'Warning: client version \"1.104.7\" != tailscaled server version \"1.106.4\"' >&2\n"
        "cat <<'EOF'\n"
        "{\n"
        "  \"BackendState\": \"Running\",\n"
        "  \"Self\": {\n"
        "    \"HostName\": \"arch-box\",\n"
        "    \"DNSName\": \"arch-box.tailnet.ts.net.\",\n"
        "    \"TailscaleIPs\": [\"100.64.0.10\", \"fd7a:115c:a1e0::10\"]\n"
        "  },\n"
        "  \"Peer\": {\n"
        "    \"peer1\": {\n"
        "      \"ID\": \"p1\",\n"
        "      \"HostName\": \"laptop\",\n"
        "      \"DNSName\": \"laptop.tailnet.ts.net.\",\n"
        "      \"OS\": \"macOS\",\n"
        "      \"TailscaleIPs\": [\"100.64.0.11\"],\n"
        "      \"CurAddr\": \"192.168.1.5:41641\",\n"
        "      \"PeerRelay\": \"198.51.100.1:41641:vni:123\",\n"
        "      \"Relay\": \"tok\",\n"
        "      \"Online\": true\n"
        "    },\n"
        "    \"peer2\": {\n"
        "      \"ID\": \"p2\",\n"
        "      \"HostName\": \"relay-box\",\n"
        "      \"DNSName\": \"relay-box.tailnet.ts.net.\",\n"
        "      \"OS\": \"linux\",\n"
        "      \"TailscaleIPs\": [\"100.64.0.12\"],\n"
        "      \"CurAddr\": \"\",\n"
        "      \"PeerRelay\": \"198.51.100.1:41641:vni:123\",\n"
        "      \"Relay\": \"fra\",\n"
        "      \"Online\": true\n"
        "    }\n"
        "  }\n"
        "}\n"
        "EOF\n";
    CHECK(write_script(tmpdir, "ts_ok_warn.sh", ok_warn_script, path, sizeof(path)) == 0);
    tr_ts_status_t st = {0};
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == 0);
    CHECK(st.available);
    CHECK(st.running);
    CHECK(strcmp(st.hostname, "arch-box") == 0);
    CHECK(strcmp(st.dns, "arch-box.tailnet.ts.net") == 0);
    CHECK(strcmp(st.ipv4, "100.64.0.10") == 0);
    CHECK(strcmp(st.ipv6, "fd7a:115c:a1e0::10") == 0);
    CHECK(strcmp(st.url, "https://arch-box.tailnet.ts.net:7443") == 0);
    CHECK(st.peer_count == 2);
    CHECK(strcmp(st.peers[0].hostname, "laptop") == 0);
    CHECK(st.peers[0].online);
    char peer_path[96] = {0};
    CHECK(tr_tailscale_peer_network_path(&st, "100.64.0.11", peer_path, sizeof(peer_path)));
    CHECK(strcmp(peer_path, "direct") == 0);
    CHECK(tr_tailscale_peer_network_path(&st, "100.64.0.12", peer_path, sizeof(peer_path)));
    CHECK(strcmp(peer_path, "peer-relay") == 0);
    unlink(path);

    /* 2. Malformed stdout, exit 0 */
    const char *bad_json_script =
        "#!/bin/sh\n"
        "echo 'not valid json'\n";
    CHECK(write_script(tmpdir, "ts_bad_json.sh", bad_json_script, path, sizeof(path)) == 0);
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == -1);
    CHECK(st.available);
    CHECK(strcmp(st.error, "Invalid tailscale status JSON") == 0);
    unlink(path);

    /* 3. Nonzero exit (1 and 127) with stderr text and no stdout */
    const char *fail_script =
        "#!/bin/sh\n"
        "echo 'failed to connect to local tailscaled' >&2\n"
        "exit 1\n";
    CHECK(write_script(tmpdir, "ts_fail.sh", fail_script, path, sizeof(path)) == 0);
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == -1);
    CHECK(strcmp(st.error, "tailscale is not running") == 0);
    unlink(path);

    const char *notfound_script =
        "#!/bin/sh\n"
        "exit 127\n";
    CHECK(write_script(tmpdir, "ts_127.sh", notfound_script, path, sizeof(path)) == 0);
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == -1);
    CHECK(strcmp(st.error, "Cannot run tailscale CLI") == 0);
    unlink(path);

    CHECK(tr_tailscale_query_with_bin(NULL, &st, 7443) == -1);
    CHECK(strcmp(st.error, "tailscale CLI not found") == 0);

    /* 4. Serve failure preserves stderr diagnostics with trailing newlines stripped */
    const char *serve_fail_script =
        "#!/bin/sh\n"
        "printf 'sending serve config: 401 Unauthorized: must be root to serve a path or Unix socket\\n\\n' >&2\n"
        "exit 1\n";
    CHECK(write_script(tmpdir, "ts_serve_fail.sh", serve_fail_script, path, sizeof(path)) == 0);
    char err[256] = {0};
    CHECK(tr_tailscale_serve_start_with_bin(path, 7442, 7443, err, sizeof(err)) == -1);
    CHECK(strcmp(err, "sending serve config: 401 Unauthorized: must be root to serve a path or Unix socket") == 0);
    unlink(path);

    /* 5. Serve success with stderr warning, exit 0 */
    const char *serve_ok_script =
        "#!/bin/sh\n"
        "echo 'Warning: client version mismatch' >&2\n"
        "exit 0\n";
    CHECK(write_script(tmpdir, "ts_serve_ok.sh", serve_ok_script, path, sizeof(path)) == 0);
    err[0] = '\0';
    CHECK(tr_tailscale_serve_start_with_bin(path, 7442, 7443, err, sizeof(err)) == 0);
    unlink(path);

    tr_ts_status_free(&st);
    rmdir(tmpdir);

    puts("test_tailscale: all checks passed");
    return 0;
}
