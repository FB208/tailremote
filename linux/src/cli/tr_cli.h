#pragma once

#include "tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TR_CLI_HTTP_OK = 0,
    TR_CLI_HTTP_NOT_RUNNING = 1,
    TR_CLI_HTTP_TIMEOUT = 2,
    TR_CLI_HTTP_ERROR = 3,
} tr_cli_http_err_t;

int tr_cli_fail(const char *msg);
uint16_t tr_cli_host_port(void);
bool tr_cli_parse_int_strict(const char *s, int *out);

tr_cli_http_err_t tr_cli_local_http(uint16_t port, const char *method, const char *path,
                                    const char *json_body, int timeout_ms,
                                    int *http_status_out, char **body_out, size_t *body_len_out);
tr_jv_t *tr_cli_fetch_status(uint16_t port, tr_cli_http_err_t *err_out);
bool tr_cli_extract_error(const char *body, size_t body_len, char *out, size_t cap);
void tr_cli_print_direct_urls(uint16_t port, const char *token);
void tr_cli_print_status_summary(const tr_jv_t *status);

int tr_cli_cmd_start(int argc, char **argv);
int tr_cli_cmd_stop(int argc, char **argv);
int tr_cli_cmd_direct(int argc, char **argv);
int tr_cli_cmd_update(int argc, char **argv);
int tr_cli_cmd_wake(int argc, char **argv);

#ifdef __cplusplus
}
#endif
