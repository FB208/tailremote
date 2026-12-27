#include "cli/tr_cli.h"
#include "host/tr_update.h"
#include "tr_proc.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef TAILREMOTE_VERSION
#define TAILREMOTE_VERSION "2.0.0"
#endif

static const char *const k_service_name = "tailremote-host.service";

static void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static void trim_trailing_ws(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
}

static bool status_is_ready(const tr_jv_t *status) {
    if (!status) return false;
    const char *url = tr_jv_str(tr_jv_get(status, "url"), "");
    const char *net_err = tr_jv_str(tr_jv_get(status, "networkError"), "");
    if (url[0] || net_err[0]) return true;
    const tr_jv_t *direct = tr_jv_get(status, "direct");
    return tr_jv_bool(tr_jv_get(direct, "enabled"), false);
}

int tr_cli_cmd_start(int argc, char **argv) {
    uint16_t port = tr_cli_host_port();
    for (int i = 0; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: tailremote start\n");
            return 0;
        }
        char msg[160];
        snprintf(msg, sizeof(msg), "Unknown option: %s", argv[i]);
        return tr_cli_fail(msg);
    }

    tr_jv_t *existing = tr_cli_fetch_status(port, NULL);
    if (existing) {
        tr_cli_print_status_summary(existing);
        tr_json_free(existing);
        return 0;
    }

    if (!tr_proc_find_in_path("systemctl")) {
        return tr_cli_fail("systemctl is not available. Start the host directly with `tailremote up`.");
    }

    const char *sd_argv[] = { "systemctl", "--user", "start", k_service_name, NULL };
    char *sd_out = NULL;
    int sd_rc = -1;
    int cap_rc = tr_proc_capture(sd_argv, 10000, 4096, true, &sd_out, NULL, &sd_rc);
    if (cap_rc != 0 || sd_rc != 0) {
        trim_trailing_ws(sd_out);
        char msg[384];
        if (sd_out && sd_out[0]) {
            snprintf(msg, sizeof(msg), "Could not start %s: %s", k_service_name, sd_out);
        } else {
            snprintf(msg, sizeof(msg), "Could not start %s.", k_service_name);
        }
        free(sd_out);
        return tr_cli_fail(msg);
    }
    free(sd_out);

    tr_jv_t *last_status = NULL;
    for (int i = 0; i < 60; ++i) {
        tr_jv_t *st = tr_cli_fetch_status(port, NULL);
        if (st) {
            tr_json_free(last_status);
            last_status = st;
            if (status_is_ready(st)) {
                tr_cli_print_status_summary(st);
                tr_json_free(last_status);
                return 0;
            }
        }
        sleep_ms(250);
    }

    if (last_status) {
        tr_cli_print_status_summary(last_status);
        tr_json_free(last_status);
        return 0;
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "Timed out waiting for TailRemote host on 127.0.0.1:%u.", (unsigned)port);
    return tr_cli_fail(msg);
}

static bool systemd_service_is_active(void) {
    if (!tr_proc_find_in_path("systemctl")) return false;
    const char *argv[] = { "systemctl", "--user", "is-active", k_service_name, NULL };
    char *out = NULL;
    int rc = -1;
    int cap_rc = tr_proc_capture(argv, 3000, 256, false, &out, NULL, &rc);
    if (cap_rc != 0 || !out) {
        free(out);
        return false;
    }
    trim_trailing_ws(out);
    bool active = (rc == 0) ||
                  strcmp(out, "active") == 0 ||
                  strcmp(out, "activating") == 0 ||
                  strcmp(out, "reloading") == 0;
    free(out);
    return active;
}

static bool pid_matches_tailremote_exe(int pid_num, const struct stat *self_exe_st,
                                       bool has_self_exe) {
    char exe_path[96];
    snprintf(exe_path, sizeof(exe_path), "/proc/%d/exe", pid_num);

    struct stat pid_exe_st;
    if (has_self_exe && stat(exe_path, &pid_exe_st) == 0 &&
        pid_exe_st.st_dev == self_exe_st->st_dev &&
        pid_exe_st.st_ino == self_exe_st->st_ino) {
        return true;
    }

    char link_buf[PATH_MAX];
    ssize_t rlen = readlink(exe_path, link_buf, sizeof(link_buf) - 1);
    if (rlen <= 0) return false;
    link_buf[rlen] = '\0';

    const char *slash = strrchr(link_buf, '/');
    const char *base = slash ? slash + 1 : link_buf;
    return strcmp(base, "tailremote") == 0 ||
           strcmp(base, "tailremote (deleted)") == 0;
}

static bool proc_has_wayland_display(int pid_num) {
    char env_path[96];
    snprintf(env_path, sizeof(env_path), "/proc/%d/environ", pid_num);
    int fd = open(env_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return true;

    char buf[4096];
    char entry[32];
    size_t elen = 0;
    bool has_wl = false;

    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            has_wl = true;
            break;
        }
        if (n == 0) break;
        for (ssize_t i = 0; i < n; ++i) {
            if (buf[i] == '\0') {
                if (elen >= 17 && strncmp(entry, "WAYLAND_DISPLAY=", 16) == 0) {
                    has_wl = true;
                    break;
                }
                elen = 0;
            } else if (elen < sizeof(entry) - 1) {
                entry[elen++] = buf[i];
            }
        }
        if (has_wl) break;
    }
    if (!has_wl && elen >= 17 && strncmp(entry, "WAYLAND_DISPLAY=", 16) == 0) {
        has_wl = true;
    }
    close(fd);
    return has_wl;
}

static bool match_tailremote_host_cmdline(int pid_num, const char *buf, size_t len,
                                          uint16_t target_port) {
    const char *argv[64];
    size_t argc = 0;
    size_t pos = 0;
    while (pos < len && argc < 64) {
        argv[argc++] = buf + pos;
        const char *nul = (const char *)memchr(buf + pos, '\0', len - pos);
        if (!nul) break;
        pos = (size_t)(nul - buf) + 1;
    }
    if (argc < 1) return false;

    if (argc == 1) {
        return target_port == 7442 && !proc_has_wayland_display(pid_num);
    }

    if (strcmp(argv[1], "up") != 0) return false;

    uint16_t proc_port = 7442;
    for (size_t i = 2; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--port") == 0) {
            int p = 0;
            if (tr_cli_parse_int_strict(argv[i + 1], &p) && p > 0 && p <= 65535) {
                proc_port = (uint16_t)p;
            }
            ++i;
        }
    }
    return proc_port == target_port;
}

static bool stop_running_up_instances(uint16_t target_port) {
    DIR *dir = opendir("/proc");
    if (!dir) return false;

    pid_t self_pid = getpid();
    uid_t my_uid = geteuid();
    struct stat self_exe_st;
    bool has_self_exe = (stat("/proc/self/exe", &self_exe_st) == 0);
    pid_t pids[32];
    size_t pid_count = 0;

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && pid_count < 32) {
        int pid_num = 0;
        if (!tr_cli_parse_int_strict(ent->d_name, &pid_num) || pid_num <= 1) continue;
        pid_t pid = (pid_t)pid_num;
        if (pid == self_pid) continue;

        char pdir[64];
        snprintf(pdir, sizeof(pdir), "/proc/%d", pid_num);
        struct stat st;
        if (stat(pdir, &st) != 0 || st.st_uid != my_uid) continue;

        if (!pid_matches_tailremote_exe(pid_num, &self_exe_st, has_self_exe)) continue;

        char cmd_path[96];
        snprintf(cmd_path, sizeof(cmd_path), "/proc/%d/cmdline", pid_num);
        int fd = open(cmd_path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;

        char buf[4096];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n <= 0) continue;
        buf[n] = '\0';

        if (match_tailremote_host_cmdline(pid_num, buf, (size_t)n, target_port)) {
            if (kill(pid, SIGTERM) == 0) {
                pids[pid_count++] = pid;
            }
        }
    }
    closedir(dir);

    if (pid_count == 0) return false;

    for (int wait_i = 0; wait_i < 100; ++wait_i) {
        bool any_alive = false;
        for (size_t i = 0; i < pid_count; ++i) {
            if (kill(pids[i], 0) == 0 || errno != ESRCH) {
                any_alive = true;
                break;
            }
        }
        if (!any_alive) break;
        sleep_ms(50);
    }
    return true;
}

int tr_cli_cmd_stop(int argc, char **argv) {
    uint16_t port = tr_cli_host_port();
    for (int i = 0; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: tailremote stop [--port <N>]\n");
            return 0;
        }
        if (strcmp(argv[i], "--port") == 0) {
            int p = 0;
            if (i + 1 >= argc || !tr_cli_parse_int_strict(argv[++i], &p) || p <= 0 || p > 65535) {
                return tr_cli_fail("Invalid --port value.");
            }
            port = (uint16_t)p;
            continue;
        }
        char msg[160];
        snprintf(msg, sizeof(msg), "Unknown option: %s", argv[i]);
        return tr_cli_fail(msg);
    }

    bool stopped = false;
    if (systemd_service_is_active()) {
        const char *sd_argv[] = { "systemctl", "--user", "stop", k_service_name, NULL };
        char *sd_out = NULL;
        int sd_rc = -1;
        int cap_rc = tr_proc_capture(sd_argv, 10000, 4096, true, &sd_out, NULL, &sd_rc);
        if (cap_rc != 0 || sd_rc != 0) {
            trim_trailing_ws(sd_out);
            char msg[384];
            if (sd_out && sd_out[0]) {
                snprintf(msg, sizeof(msg), "Could not stop %s: %s", k_service_name, sd_out);
            } else {
                snprintf(msg, sizeof(msg), "Could not stop %s.", k_service_name);
            }
            free(sd_out);
            return tr_cli_fail(msg);
        }
        free(sd_out);
        stopped = true;
    }

    if (stop_running_up_instances(port)) {
        stopped = true;
    }

    printf("%s\n", stopped ? "Stopped TailRemote." : "TailRemote is not running.");
    return 0;
}

static int run_shell_command_sync(const char *cmd) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 1;
}

int tr_cli_cmd_update(int argc, char **argv) {
    bool check_only = false;
    for (int i = 0; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: tailremote update [--check]\n");
            return 0;
        }
        if (strcmp(argv[i], "--check") == 0) {
            check_only = true;
            continue;
        }
        char msg[160];
        snprintf(msg, sizeof(msg), "Unknown option: %s", argv[i]);
        return tr_cli_fail(msg);
    }

    tr_update_info_t info;
    if (!tr_update_fetch(TAILREMOTE_VERSION, NULL, &info)) {
        return tr_cli_fail("Could not check for updates.");
    }

    if (!info.available || !info.latest[0]) {
        printf("Up to date (%s).\n", info.current[0] ? info.current : TAILREMOTE_VERSION);
        return 0;
    }

    char cmd[1024];
    bool has_cmd = tr_update_format_command(info.latest, info.pkg_url, info.sha256, cmd, sizeof(cmd));

    if (check_only) {
        printf("Current:  %s\n", info.current[0] ? info.current : TAILREMOTE_VERSION);
        printf("Latest:   %s\n", info.latest);
        if (info.release_url[0]) {
            printf("Release:  %s\n", info.release_url);
        }
        if (has_cmd) {
            printf("Command:  %s\n", cmd);
        } else {
            printf("Note:     Automatic updates are not available on this distribution. Download the latest release from GitHub.\n");
        }
        return 0;
    }

    if (!has_cmd) {
        char msg[512];
        snprintf(msg, sizeof(msg),
                 "Automatic updates are not available on this distribution. Download v%s from %s",
                 info.latest,
                 info.release_url[0] ? info.release_url
                                     : "https://github.com/FB208/tailremote/releases");
        return tr_cli_fail(msg);
    }

    printf("Updating %s -> %s...\n",
           info.current[0] ? info.current : TAILREMOTE_VERSION,
           info.latest);
    fflush(stdout);

    int rc = run_shell_command_sync(cmd);
    if (rc != 0) {
        fprintf(stderr, "Error: Update command failed (exit %d).\n", rc);
        fprintf(stderr, "Command: %s\n", cmd);
        return 1;
    }
    return 0;
}
