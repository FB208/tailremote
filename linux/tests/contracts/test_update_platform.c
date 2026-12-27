#include "host/tr_update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int g_plat_checks = 0;

#define PCHECK(cond)                                                                     \
    do {                                                                                 \
        ++g_plat_checks;                                                                 \
        if (!(cond)) {                                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
            exit(1);                                                                     \
        }                                                                                \
    } while (0)

static void mkdir_p_two(const char *root, const char *sub) {
    char p[512];
    snprintf(p, sizeof(p), "%s/var", root);
    (void)mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/var/lib", root);
    (void)mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/var/lib/%s", root, sub);
    (void)mkdir(p, 0755);
}

static void write_file_mode(const char *path, const char *content, mode_t mode) {
    FILE *f = fopen(path, "w");
    PCHECK(f != NULL);
    PCHECK(fputs(content, f) >= 0);
    PCHECK(fclose(f) == 0);
    PCHECK(chmod(path, mode) == 0);
}

static void test_platform_key_roots(void) {
    char root[] = "/tmp/tr-plat-root-XXXXXX";
    PCHECK(mkdtemp(root) != NULL);

    /* Empty root (Fedora / Alpine / openSUSE): unsupported -> NULL */
    PCHECK(tr_update_platform_key_at(root) == NULL);

    /* Debian/Ubuntu dpkg status only */
    mkdir_p_two(root, "dpkg");
    char dpkg_status[512];
    snprintf(dpkg_status, sizeof(dpkg_status), "%s/var/lib/dpkg/status", root);
    write_file_mode(dpkg_status, "Package: base-files\n", 0644);
    const char *deb_key = tr_update_platform_key_at(root);
#if defined(__aarch64__) || defined(__arm64__)
    PCHECK(deb_key && strcmp(deb_key, "linux-deb-arm64") == 0);
#elif defined(__x86_64__) || defined(__amd64__)
    PCHECK(deb_key && strcmp(deb_key, "linux-deb-amd64") == 0);
#else
    PCHECK(deb_key == NULL);
#endif

    /* Both dpkg and pacman present: Arch takes precedence on x86_64, else NULL */
    mkdir_p_two(root, "pacman");
    char pacman_local[512];
    snprintf(pacman_local, sizeof(pacman_local), "%s/var/lib/pacman/local", root);
    PCHECK(mkdir(pacman_local, 0755) == 0);
    const char *both_key = tr_update_platform_key_at(root);
#if defined(__x86_64__) || defined(__amd64__)
    PCHECK(both_key && strcmp(both_key, "linux-arch-x86_64") == 0);
#else
    PCHECK(both_key == NULL);
#endif

    /* Pacman only */
    PCHECK(unlink(dpkg_status) == 0);
    const char *arch_key = tr_update_platform_key_at(root);
#if defined(__x86_64__) || defined(__amd64__)
    PCHECK(arch_key && strcmp(arch_key, "linux-arch-x86_64") == 0);
#else
    PCHECK(arch_key == NULL);
#endif

    /* Cleanup */
    char p[512];
    (void)rmdir(pacman_local);
    snprintf(p, sizeof(p), "%s/var/lib/pacman", root);
    (void)rmdir(p);
    snprintf(p, sizeof(p), "%s/var/lib/dpkg", root);
    (void)rmdir(p);
    snprintf(p, sizeof(p), "%s/var/lib", root);
    (void)rmdir(p);
    snprintf(p, sizeof(p), "%s/var", root);
    (void)rmdir(p);
    (void)rmdir(root);
}

static void test_unsupported_manifest_and_commands(void) {
    static const char *const k_unsupported[] = {
        NULL, "", "linux-rpm-x86_64", "linux-apk-x86_64", "linux-arch-aarch64", "linux-unknown"
    };
    const char *manifest =
        "{"
        "  \"version\": \"2.5.0\","
        "  \"notes\": \"Release notes preserved\","
        "  \"releaseUrl\": \"https://github.com/FB208/tailremote/releases/tag/v2.5.0\","
        "  \"platforms\": {"
        "    \"linux-arch-x86_64\": {\"version\": \"2.5.0\", \"urls\": [\"https://github.com/FB208/tailremote/releases/download/v2.5.0/tailremote-2.5.0-1-x86_64.pkg.tar.zst\"], \"sha256\": \"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"},"
        "    \"linux-rpm-x86_64\": {\"version\": \"2.5.9\", \"urls\": [\"https://github.com/FB208/tailremote/releases/download/v2.5.9/tailremote.rpm\"], \"sha256\": \"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}"
        "  }"
        "}";
    const char *trusted_arch_url =
        "https://github.com/FB208/tailremote/releases/download/v2.5.0/tailremote-2.5.0-1-x86_64.pkg.tar.zst";
    const char *good_sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    for (size_t i = 0; i < sizeof(k_unsupported) / sizeof(k_unsupported[0]); ++i) {
        tr_update_info_t info;
        PCHECK(tr_update_parse_manifest_for_platform(manifest, strlen(manifest), "2.4.0",
                                                     k_unsupported[i], &info));
        PCHECK(info.available == true);
        PCHECK(strcmp(info.latest, "2.5.0") == 0);
        PCHECK(strcmp(info.notes, "Release notes preserved") == 0);
        PCHECK(strcmp(info.release_url,
                      "https://github.com/FB208/tailremote/releases/tag/v2.5.0") == 0);
        PCHECK(info.pkg_url[0] == '\0');
        PCHECK(info.sha256[0] == '\0');

        char cmd[1024];
        memset(cmd, 'X', sizeof(cmd));
        PCHECK(!tr_update_format_command_for_platform("2.5.0", NULL, NULL,
                                                      k_unsupported[i], cmd, sizeof(cmd)));
        PCHECK(cmd[0] == '\0');
        PCHECK(!tr_update_format_command_for_platform("2.5.0", trusted_arch_url, good_sha,
                                                      k_unsupported[i], cmd, sizeof(cmd)));
        PCHECK(cmd[0] == '\0');
    }
}

static void test_unsupported_terminal_launch_refused(void) {
    char tmpdir[] = "/tmp/tr-plat-term-XXXXXX";
    PCHECK(mkdtemp(tmpdir) != NULL);

    char foot_path[320], marker_path[320], script[512];
    snprintf(foot_path, sizeof(foot_path), "%s/foot", tmpdir);
    snprintf(marker_path, sizeof(marker_path), "%s/spawned", tmpdir);
    snprintf(script, sizeof(script), "#!/bin/sh\nprintf '%%s\\n' \"$*\" > '%s'\nexit 0\n", marker_path);
    write_file_mode(foot_path, script, 0755);

    const char *orig_path = getenv("PATH");
    char *saved_path = orig_path ? strdup(orig_path) : NULL;
    PCHECK(setenv("PATH", tmpdir, 1) == 0);

    const char *trusted_url =
        "https://github.com/FB208/tailremote/releases/download/v2.5.0/tailremote-2.5.0-1-x86_64.pkg.tar.zst";
    PCHECK(!tr_update_launch_terminal_for_platform("2.5.0", trusted_url, NULL, NULL));
    PCHECK(!tr_update_launch_terminal_for_platform("2.5.0", trusted_url, NULL, ""));
    PCHECK(!tr_update_launch_terminal_for_platform("2.5.0", trusted_url, NULL, "linux-rpm-x86_64"));
    PCHECK(!tr_update_launch_terminal_for_platform("2.5.0", trusted_url, NULL, "linux-apk-x86_64"));
    PCHECK(access(marker_path, F_OK) != 0);

    if (saved_path) {
        PCHECK(setenv("PATH", saved_path, 1) == 0);
        free(saved_path);
    } else {
        unsetenv("PATH");
    }
    (void)unlink(marker_path);
    (void)unlink(foot_path);
    (void)rmdir(tmpdir);
}

static void test_terminal_launch_fallthrough(void) {
    char tmpdir[] = "/tmp/tr-update-term-XXXXXX";
    PCHECK(mkdtemp(tmpdir) != NULL);

    char xdg_path[256], ghostty_path[256], foot_path[256], marker_path[256];
    snprintf(xdg_path, sizeof(xdg_path), "%s/xdg-terminal-exec", tmpdir);
    snprintf(ghostty_path, sizeof(ghostty_path), "%s/ghostty", tmpdir);
    snprintf(foot_path, sizeof(foot_path), "%s/foot", tmpdir);
    snprintf(marker_path, sizeof(marker_path), "%s/launched", tmpdir);

    write_file_mode(xdg_path, "#!/bin/sh\nexit 1\n", 0755);
    write_file_mode(ghostty_path, "#!/bin/sh\nexit 1\n", 0755);

    const char *orig_path = getenv("PATH");
    char *saved_path = orig_path ? strdup(orig_path) : NULL;
    PCHECK(setenv("PATH", tmpdir, 1) == 0);

    PCHECK(!tr_update_launch_terminal_for_platform("2.2.0", NULL, NULL, "linux-arch-x86_64"));

    char foot_script[384];
    snprintf(foot_script, sizeof(foot_script), "#!/bin/sh\n: > '%s'\nexit 0\n", marker_path);
    write_file_mode(foot_path, foot_script, 0755);
    PCHECK(tr_update_launch_terminal_for_platform("2.2.0", NULL, NULL, "linux-arch-x86_64"));
    bool launched = false;
    struct timespec nap = { 0, 10 * 1000 * 1000L };
    for (int i = 0; i < 100; ++i) {
        if (access(marker_path, F_OK) == 0) {
            launched = true;
            break;
        }
        nanosleep(&nap, NULL);
    }
    PCHECK(launched);

    if (saved_path) {
        PCHECK(setenv("PATH", saved_path, 1) == 0);
        free(saved_path);
    } else {
        unsetenv("PATH");
    }
    (void)unlink(marker_path);
    (void)unlink(foot_path);
    (void)unlink(ghostty_path);
    (void)unlink(xdg_path);
    (void)rmdir(tmpdir);
}

int test_update_platform_contracts(void) {
    test_platform_key_roots();
    test_unsupported_manifest_and_commands();
    test_unsupported_terminal_launch_refused();
    test_terminal_launch_fallthrough();
    return g_plat_checks;
}
