#include "transfer/tr_transfer_internal.h"

#undef NDEBUG
#include <assert.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static void handle(tailhttp_conn_t *conn, const tailhttp_req_t *req, void *ctx) {
    tr_transfer_download(ctx, conn, req);
}
static void request(uint16_t port, const char *token, int status, const char *body) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in addr = {.sin_family=AF_INET, .sin_port=htons(port),
        .sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    char buf[16384];
    int n = snprintf(buf, sizeof(buf), "GET /api/files/download?token=%s HTTP/1.1\r\n"
                     "Host: 127.0.0.1\r\nConnection: close\r\n\r\n", token);
    assert(write(fd, buf, (size_t)n) == n);
    size_t got = 0;
    ssize_t r;
    while ((r = read(fd, buf + got, sizeof(buf) - got - 1)) > 0) got += (size_t)r;
    close(fd);
    buf[got] = 0;
    char expected[40];
    snprintf(expected, sizeof(expected), "HTTP/1.1 %d", status);
    assert(strstr(buf, expected) == buf);
    if (body) {
        assert(!strcmp(strstr(buf, "\r\n\r\n") + 4, body));
        assert(strstr(buf, "Content-Length: 11\r\n"));
        assert(strstr(buf, "Content-Disposition: attachment; filename=\"file.txt\"; filename*=UTF-8''file.txt\r\n"));
    }
}
static uint8_t *encode_frame(tr_transfer_t *t, const char *mime, const char *data, size_t *len) {
    return tr_transfer_encode_clipboard(t, mime, (const uint8_t *)data, strlen(data), len);
}

#ifdef TR_TEST_CLIPBOARD_POLL
void test_clipboard_poll(const char *dir);
#endif

int main(void) {
    char dir[] = "/tmp/tr-export-XXXXXX";
    assert(mkdtemp(dir));
    assert(setenv("HOME", dir, 1) == 0);
    tr_transfer_t *t = tr_transfer_create();
    assert(t);
    size_t len;
    uint8_t *frame = encode_frame(t, "text/plain;charset=utf-8", "hello", &len);
    const uint8_t text[] = {0x12, 0, 5, 0, 0, 0, 'h','e','l','l','o'};
    assert(len == sizeof(text) && !memcmp(frame, text, len)); free(frame);
    frame = encode_frame(t, "text/plain", "", &len);
    assert(len == 1 && frame[0] == 0x15); free(frame);
    char path[1024], uri[1200];
    snprintf(path, sizeof(path), "%s/file.txt", dir);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "export-file", 11) == 11); close(fd);
    snprintf(uri, sizeof(uri), "file://%s\r\n", path);
    frame = encode_frame(t, "text/uri-list", uri, &len);
    assert(len == 3+8+2+64+2+8 && frame[0] == 0x13 && frame[1] == 1 && frame[2] == 0);
    assert(frame[3] == 11 && frame[11] == 64 && frame[12] == 0 && frame[77] == 8);
    char token[65]; memcpy(token, frame+13, 64); token[64]=0; free(frame);
    tailhttp_config_t cfg = {.bind_addr="127.0.0.1", .on_request=handle, .userdata=t};
    tailhttp_server_t *srv = tailhttp_create(&cfg);
    assert(srv && tailhttp_start(srv) == 0);
    uint16_t port = tailhttp_port(srv);
    request(port, token, 200, "export-file");
    request(port, token, 200, "export-file");
    char many[20000] = {0};
    for (int i = 0; i < 20; i++) strcat(many, uri);
    frame = encode_frame(t, "text/uri-list", many, &len);
    assert(frame && frame[0] == 0x13 && frame[1] == 16 && frame[2] == 0); free(frame);
    request(port, "", 404, NULL);
    request(port, "../file.txt", 404, NULL);
    request(port, "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 404, NULL);
    for (int i = 0; i < 64; i++) {
        frame = encode_frame(t, "text/uri-list", uri, &len); assert(frame[0] == 0x13); free(frame);
    }
    request(port, token, 404, NULL);
    frame = encode_frame(t, "text/uri-list", uri, &len);
    memcpy(token, frame+13, 64); token[64]=0; free(frame);
    assert(unlink(path) == 0);
    assert(symlink("/etc/passwd", path) == 0);
    request(port, token, 404, NULL);
    frame = encode_frame(t, "text/uri-list", uri, &len);
    assert(len == 1 && frame[0] == 0x15); free(frame);
    char unsafe[1500]; snprintf(unsafe, sizeof(unsafe), "file://%s/../file.txt", dir);
    frame = encode_frame(t, "text/uri-list", unsafe, &len);
    assert(len == 1 && frame[0] == 0x15); free(frame);
    tailhttp_stop(srv); tailhttp_destroy(srv);
    assert(unlink(path) == 0);
    assert(mkfifo(path, 0600) == 0);
    frame = encode_frame(t, "text/uri-list", uri, &len);
    assert(len == 1 && frame[0] == 0x15); free(frame);
    tr_transfer_destroy(t);
    unlink(path);
#ifdef TR_TEST_CLIPBOARD_POLL
    test_clipboard_poll(dir);
#endif
    char cleanup[1200];
    snprintf(cleanup, sizeof(cleanup), "%s/.cache/tailremote/drops", dir); rmdir(cleanup);
    snprintf(cleanup, sizeof(cleanup), "%s/.cache/tailremote", dir); rmdir(cleanup);
    snprintf(cleanup, sizeof(cleanup), "%s/.cache", dir); rmdir(cleanup); rmdir(dir);
    puts("test_transfer_export: OK");
    return 0;
}
