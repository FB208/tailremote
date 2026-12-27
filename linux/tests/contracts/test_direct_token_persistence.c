#include "host/tr_host_internal.h"
#include "tr_settings.h"
#include "wol/tr_wol.h"

#undef NDEBUG
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool g_tailscale_installed = false;

bool tr_tailscale_is_installed(void) { return g_tailscale_installed; }
int tr_tailscale_query(tr_ts_status_t *out, uint16_t https_port) {
    (void)out; (void)https_port; return -1;
}
size_t tr_tailscale_local_ipv4s(char out[][64], size_t max_out) {
    (void)out; (void)max_out; return 0;
}
int tr_tailscale_serve_start(uint16_t lp, uint16_t hp, char *err, size_t cap) {
    (void)lp; (void)hp; (void)err; (void)cap; return -1;
}
int tr_tailscale_serve_stop(uint16_t hp) { (void)hp; return 0; }
bool tr_tailscale_serve_is_active(uint16_t hp) { (void)hp; return false; }
void tr_ts_status_free(tr_ts_status_t *st) { (void)st; }

tr_input_t *tr_input_create(void) { return NULL; }
void tr_input_destroy(tr_input_t *in) { (void)in; }
void tr_input_set_idle_inhibit(tr_input_t *in, bool active) { (void)in; (void)active; }
void tr_sleep_inhibit_init(tr_sleep_inhibit_t *inh) { if (inh) { inh->pid = -1; inh->pipe_fd = -1; } }
void tr_sleep_inhibit_set(tr_sleep_inhibit_t *inh, bool active) { (void)inh; (void)active; }
bool tr_omarchy_read_theme(tr_omarchy_theme_t *out) { if (out) memset(out, 0, sizeof(*out)); return false; }
int tr_omarchy_notify(const char *t, const char *b) { (void)t; (void)b; return 0; }
tr_transfer_t *tr_transfer_create(void) { return NULL; }
void tr_transfer_destroy(tr_transfer_t *t) { (void)t; }

bool tr_capture_is_active(const tr_capture_t *cap) { (void)cap; return false; }
int tr_capture_list_displays(tr_display_t *out, int max_out) { (void)out; (void)max_out; return 0; }
int tr_capture_ensure_headless(int w, int h, int fps, float sc, char *n, size_t cap, bool *cr) {
    (void)w; (void)h; (void)fps; (void)sc; (void)n; (void)cap; (void)cr; return -1;
}
int tr_capture_remove_headless(const char *name) { (void)name; return 0; }

void tr_host_lock_start(tr_host_t *host) { (void)host; }
void tr_host_lock_stop(tr_host_t *host) { (void)host; }
int tr_host_start_http(tr_host_t *host) { (void)host; return -1; }
tailhttp_server_t *tr_host_start_direct_listener(tr_host_t *host, uint16_t port) {
    (void)host; (void)port; return NULL;
}
bool tr_host_refresh_tailscale_state(tr_host_t *host, bool force) { (void)host; (void)force; return false; }
void tr_host_teardown_session_resources(tr_session_t *s) { (void)s; }
void tr_host_peers_cancel(tr_host_t *host) { (void)host; }
void tr_host_peers_stop(tr_host_t *host) { (void)host; }

const char *tr_update_platform_key(void) { return NULL; }
bool tr_update_launch_terminal(const char *v, const char *u, const char *s) {
    (void)v; (void)u; (void)s; return false;
}
bool tr_update_refresh_if_stale(const char *v, const atomic_bool *stop, tr_update_info_t *info,
                                uint64_t *checked, uint64_t now, uint64_t min_age) {
    (void)v; (void)stop; (void)info; (void)checked; (void)now; (void)min_age; return false;
}

size_t tr_wol_active_lan_interfaces(tr_lan_iface_t *out, size_t cap) { (void)out; (void)cap; return 0; }
tr_mdns_t *tr_mdns_start(const tr_mdns_config_t *cfg) { (void)cfg; return NULL; }
void tr_mdns_stop(tr_mdns_t *mdns) { (void)mdns; }
bool tr_mdns_matches(const tr_mdns_t *mdns, const tr_mdns_config_t *cfg) { (void)mdns; (void)cfg; return false; }

static void cleanup_settings_dir(const char *dir, const char *cfg_dir, const char *settings_path) {
    char lock_path[PATH_MAX];
    snprintf(lock_path, sizeof(lock_path), "%s.lock", settings_path);
    (void)unlink(settings_path);
    (void)unlink(lock_path);
    (void)rmdir(cfg_dir);
    (void)rmdir(dir);
}

static void test_fresh_normal_mode_persists_token_across_restarts(void) {
    char tmpl[] = "/tmp/tr-direct-tok-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);

    char cfg_dir[PATH_MAX];
    char settings_path[PATH_MAX];
    snprintf(cfg_dir, sizeof(cfg_dir), "%s/cfg", dir);
    snprintf(settings_path, sizeof(settings_path), "%s/settings.json", cfg_dir);
    assert(setenv("TAILREMOTE_SETTINGS_PATH", settings_path, 1) == 0);

    g_tailscale_installed = false;

    tr_host_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port = 7442;
    cfg.https_port = TR_TS_DEFAULT_HTTPS_PORT;

    tr_host_t *h1 = tr_host_create(&cfg);
    assert(h1 != NULL);
    char tok1[65];
    snprintf(tok1, sizeof(tok1), "%s", tr_host_direct_token(h1));
    assert(tr_host_is_short_direct_token(tok1));
    tr_host_destroy(h1);

    struct stat st;
    assert(lstat(settings_path, &st) == 0);
    assert((st.st_mode & 0777) == 0600);

    tr_direct_settings_t ds;
    tr_settings_load_direct(&ds);
    assert(ds.has_enabled && ds.enabled);
    assert(ds.port == TR_DIRECT_DEFAULT_PORT);
    assert(strcmp(ds.token, tok1) == 0);

    tr_host_t *h2 = tr_host_create(&cfg);
    assert(h2 != NULL);
    assert(strcmp(tr_host_direct_token(h2), tok1) == 0);
    tr_host_destroy(h2);

    /* Ephemeral --direct mode must not overwrite the saved settings.json token. */
    tr_host_config_t direct_cfg = cfg;
    direct_cfg.direct_mode = true;
    tr_host_t *h3 = tr_host_create(&direct_cfg);
    assert(h3 != NULL);
    assert(tr_host_is_short_direct_token(tr_host_direct_token(h3)));
    tr_host_destroy(h3);

    tr_settings_load_direct(&ds);
    assert(ds.has_enabled && ds.enabled);
    assert(strcmp(ds.token, tok1) == 0);

    unsetenv("TAILREMOTE_SETTINGS_PATH");
    cleanup_settings_dir(dir, cfg_dir, settings_path);
}

static void test_enabled_without_token_preserves_port_and_persists_token(void) {
    char tmpl[] = "/tmp/tr-direct-tok-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);

    char cfg_dir[PATH_MAX];
    char settings_path[PATH_MAX];
    snprintf(cfg_dir, sizeof(cfg_dir), "%s/cfg", dir);
    snprintf(settings_path, sizeof(settings_path), "%s/settings.json", cfg_dir);
    assert(setenv("TAILREMOTE_SETTINGS_PATH", settings_path, 1) == 0);

    const char *seed = "{\"directNetwork\":{\"enabled\":true,\"port\":7455},\"shareTab\":\"direct\"}";
    assert(tr_settings_write_atomic_0600(settings_path, seed, strlen(seed)));

    g_tailscale_installed = true;

    tr_host_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port = 7442;
    cfg.https_port = TR_TS_DEFAULT_HTTPS_PORT;

    tr_host_t *h1 = tr_host_create(&cfg);
    assert(h1 != NULL);
    char tok1[65];
    snprintf(tok1, sizeof(tok1), "%s", tr_host_direct_token(h1));
    assert(tr_host_is_short_direct_token(tok1));
    tr_host_destroy(h1);

    tr_direct_settings_t ds;
    tr_settings_load_direct(&ds);
    assert(ds.has_enabled && ds.enabled);
    assert(ds.port == 7455);
    assert(strcmp(ds.token, tok1) == 0);
    assert(tr_settings_load_share_tab_is_direct());

    tr_host_t *h2 = tr_host_create(&cfg);
    assert(h2 != NULL);
    assert(strcmp(tr_host_direct_token(h2), tok1) == 0);
    tr_host_destroy(h2);

    unsetenv("TAILREMOTE_SETTINGS_PATH");
    cleanup_settings_dir(dir, cfg_dir, settings_path);
}

static void test_preconfigured_token_and_ephemeral_fresh_setup(void) {
    char tmpl[] = "/tmp/tr-direct-tok-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);

    char cfg_dir[PATH_MAX];
    char settings_path[PATH_MAX];
    snprintf(cfg_dir, sizeof(cfg_dir), "%s/cfg", dir);
    snprintf(settings_path, sizeof(settings_path), "%s/settings.json", cfg_dir);
    assert(setenv("TAILREMOTE_SETTINGS_PATH", settings_path, 1) == 0);

    /* Fresh --direct ephemeral mode must not create settings.json. */
    g_tailscale_installed = false;
    tr_host_config_t direct_cfg;
    memset(&direct_cfg, 0, sizeof(direct_cfg));
    direct_cfg.port = 7442;
    direct_cfg.https_port = TR_TS_DEFAULT_HTTPS_PORT;
    direct_cfg.direct_mode = true;

    tr_host_t *hd = tr_host_create(&direct_cfg);
    assert(hd != NULL);
    assert(tr_host_is_short_direct_token(tr_host_direct_token(hd)));
    tr_host_sync_direct_mdns(hd);
    tr_host_destroy(hd);

    struct stat st;
    assert(lstat(settings_path, &st) != 0);

    /* Persistent deviceId survives save_direct and save_share_tab_is_direct. */
    char dev_id1[64] = {0}, dev_id2[64] = {0};
    assert(tr_settings_load_or_create_device_id(dev_id1, sizeof(dev_id1)));
    assert(tr_settings_is_valid_device_id(dev_id1));

    /* Pre-configured token in settings.json must not be overwritten. */
    tr_direct_settings_t seed;
    memset(&seed, 0, sizeof(seed));
    seed.enabled = true;
    seed.port = 7446;
    snprintf(seed.token, sizeof(seed.token), "ABCD23");
    assert(tr_settings_save_direct(&seed));

    tr_host_config_t normal_cfg;
    memset(&normal_cfg, 0, sizeof(normal_cfg));
    normal_cfg.port = 7442;
    normal_cfg.https_port = TR_TS_DEFAULT_HTTPS_PORT;

    tr_host_t *hn = tr_host_create(&normal_cfg);
    assert(hn != NULL);
    assert(strcmp(tr_host_direct_token(hn), "ABCD23") == 0);
    tr_host_destroy(hn);

    tr_direct_settings_t loaded;
    tr_settings_load_direct(&loaded);
    assert(loaded.has_enabled && loaded.enabled);
    assert(loaded.port == 7446);
    assert(strcmp(loaded.token, "ABCD23") == 0);
    assert(tr_settings_save_share_tab_is_direct(true));
    assert(tr_settings_load_or_create_device_id(dev_id2, sizeof(dev_id2)));
    assert(strcmp(dev_id1, dev_id2) == 0);

    FILE *fp = fopen(settings_path, "rb");
    assert(fp != NULL);
    char raw_json[1024] = {0};
    size_t raw_n = fread(raw_json, 1, sizeof(raw_json) - 1, fp);
    fclose(fp);
    tr_jv_t *on_disk = tr_json_parse(raw_json, raw_n);
    assert(tr_jv_is_obj(on_disk));
    assert(strcmp(tr_jv_str(tr_jv_get(on_disk, "deviceId"), ""), dev_id1) == 0);
    tr_json_free(on_disk);

    unsetenv("TAILREMOTE_SETTINGS_PATH");
    cleanup_settings_dir(dir, cfg_dir, settings_path);
}

int main(void) {
    test_fresh_normal_mode_persists_token_across_restarts();
    test_enabled_without_token_preserves_port_and_persists_token();
    test_preconfigured_token_and_ephemeral_fresh_setup();
    printf("test_direct_token_persistence: PASS\n");
    return 0;
}
