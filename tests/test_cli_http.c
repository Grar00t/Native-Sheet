/* End-to-end CLI and loopback HTTP server security/functional tests. */
#define _POSIX_C_SOURCE 200809L
#include "ns_base.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_pass, g_fail;

#define CHECK(cond, ...)                                                           \
    do {                                                                           \
        if (cond) g_pass++;                                                        \
        else {                                                                     \
            g_fail++;                                                              \
            fprintf(stderr, "%s:%d: FAIL: ", __FILE__, __LINE__);                  \
            fprintf(stderr, __VA_ARGS__);                                          \
            fputc('\n', stderr);                                                   \
        }                                                                          \
    } while (0)

static int run_cli(const char *bin, char *const argv[], NsBuf *out, NsBuf *err)
{
    int op[2], ep[2];
    if (pipe(op) != 0 || pipe(ep) != 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(op[1], STDOUT_FILENO);
        dup2(ep[1], STDERR_FILENO);
        close(op[0]); close(op[1]);
        close(ep[0]); close(ep[1]);
        execv(bin, argv);
        _exit(127);
    }
    close(op[1]);
    close(ep[1]);
    char buf[4096];
    ssize_t n;
    while ((n = read(op[0], buf, sizeof buf)) > 0) if (out) nsb_put(out, buf, (size_t)n);
    while ((n = read(ep[0], buf, sizeof buf)) > 0) if (err) nsb_put(err, buf, (size_t)n);
    close(op[0]);
    close(ep[0]);
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static bool http_raw(int port, const char *req, size_t req_len, NsBuf *resp)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct timeval tv = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) != 0) { close(fd); return false; }
    size_t sent = 0;
    while (sent < req_len) {
        ssize_t w = send(fd, req + sent, req_len - sent, 0);
        if (w <= 0) { close(fd); return false; }
        sent += (size_t)w;
    }
    char buf[8192];
    ssize_t r;
    while ((r = recv(fd, buf, sizeof buf, 0)) > 0) nsb_put(resp, buf, (size_t)r);
    close(fd);
    return resp->len > 0;
}

static int resp_status(const NsBuf *resp)
{
    if (!resp->data || resp->len < 12 || memcmp(resp->data, "HTTP/1.1 ", 9) != 0) return -1;
    return atoi(resp->data + 9);
}

static const char *resp_body(const NsBuf *resp, size_t *body_len)
{
    if (!resp->data) return NULL;
    for (size_t i = 0; i + 4 <= resp->len; i++) {
        if (!memcmp(resp->data + i, "\r\n\r\n", 4)) {
            if (body_len) *body_len = resp->len - (i + 4);
            return resp->data + i + 4;
        }
    }
    return NULL;
}

static void test_cli(const char *bin)
{
    NsBuf out = {0}, err = {0};

    /* --version */
    char *v_args[] = {(char *)bin, "--version", NULL};
    int rc = run_cli(bin, v_args, &out, &err);
    CHECK(rc == 0 && strstr(nsb_cstr(&out), "Native Sheet 1.0.0") != NULL, "--version rc=%d", rc);
    nsb_clear(&out); nsb_clear(&err);

    /* --help */
    char *h_args[] = {(char *)bin, "--help", NULL};
    rc = run_cli(bin, h_args, &out, &err);
    CHECK(rc == 0 && strstr(nsb_cstr(&out), "127.0.0.1 only") != NULL, "--help rc=%d", rc);
    nsb_clear(&out); nsb_clear(&err);

    /* functions count == 461 */
    char *f_args[] = {(char *)bin, "functions", NULL};
    rc = run_cli(bin, f_args, &out, &err);
    size_t lines = 0;
    for (size_t i = 0; i < out.len; i++) if (out.data[i] == '\n') lines++;
    CHECK(rc == 0 && lines == 461, "functions rc=%d lines=%zu", rc, lines);
    nsb_clear(&out); nsb_clear(&err);

    /* eval success, error value, and parse error (must exit cleanly with 0 leaks under LSan) */
    char *e1[] = {(char *)bin, "eval", "=SUM(10,20,12)", NULL};
    rc = run_cli(bin, e1, &out, &err);
    CHECK(rc == 0 && !strcmp(nsb_cstr(&out), "42\n"), "eval ok rc=%d out=%s", rc, nsb_cstr(&out));
    nsb_clear(&out); nsb_clear(&err);

    char *e2[] = {(char *)bin, "eval", "=1/0", NULL};
    rc = run_cli(bin, e2, &out, &err);
    CHECK(rc == 2 && !strcmp(nsb_cstr(&out), "#DIV/0!\n"), "eval #DIV/0! rc=%d", rc);
    nsb_clear(&out); nsb_clear(&err);

    char *e3[] = {(char *)bin, "eval", "=SUM(", NULL};
    rc = run_cli(bin, e3, &out, &err);
    CHECK(rc == 1 && strstr(nsb_cstr(&err), "cannot be parsed") != NULL, "eval parse err rc=%d err=%s", rc, nsb_cstr(&err));
    nsb_clear(&out); nsb_clear(&err);

    /* Security rejections: non-loopback host and invalid port */
    char *b1[] = {(char *)bin, "--host", "0.0.0.0", "--no-browser", NULL};
    rc = run_cli(bin, b1, &out, &err);
    CHECK(rc == 64 && strstr(nsb_cstr(&err), "loopback") != NULL, "reject 0.0.0.0 rc=%d", rc);
    nsb_clear(&out); nsb_clear(&err);

    char *b2[] = {(char *)bin, "--port", "70000", "--no-browser", NULL};
    rc = run_cli(bin, b2, &out, &err);
    CHECK(rc == 64 && strstr(nsb_cstr(&err), "invalid port") != NULL, "reject bad port rc=%d", rc);
    nsb_clear(&out); nsb_clear(&err);

    char *b3[] = {(char *)bin, "--port", "abc", "--no-browser", NULL};
    rc = run_cli(bin, b3, &out, &err);
    CHECK(rc == 64 && strstr(nsb_cstr(&err), "invalid port") != NULL, "reject non-numeric port rc=%d", rc);
    nsb_clear(&out); nsb_clear(&err);

    char *b4[] = {(char *)bin, "--port", "8080xyz", "--no-browser", NULL};
    rc = run_cli(bin, b4, &out, &err);
    CHECK(rc == 64 && strstr(nsb_cstr(&err), "invalid port") != NULL, "reject trailing-junk port rc=%d", rc);
    nsb_clear(&out); nsb_clear(&err);

    char *b5[] = {(char *)bin, "--port", NULL};
    rc = run_cli(bin, b5, &out, &err);
    CHECK(rc == 64 && strstr(nsb_cstr(&err), "invalid port") != NULL, "reject missing port arg rc=%d", rc);
    nsb_clear(&out); nsb_clear(&err);

    /* convert + recalc round-trip */
    unsigned char rnd[4] = {0};
    ns_os_random_bytes(rnd, sizeof rnd);
    char csv_in[128], xlsx_mid[128], xlsx_rec[128], csv_out[128];
    snprintf(csv_in, sizeof csv_in, "/tmp/ns-cli-%02x%02x%02x%02x-in.csv", rnd[0], rnd[1], rnd[2], rnd[3]);
    snprintf(xlsx_mid, sizeof xlsx_mid, "/tmp/ns-cli-%02x%02x%02x%02x-mid.xlsx", rnd[0], rnd[1], rnd[2], rnd[3]);
    snprintf(xlsx_rec, sizeof xlsx_rec, "/tmp/ns-cli-%02x%02x%02x%02x-rec.xlsx", rnd[0], rnd[1], rnd[2], rnd[3]);
    snprintf(csv_out, sizeof csv_out, "/tmp/ns-cli-%02x%02x%02x%02x-out.csv", rnd[0], rnd[1], rnd[2], rnd[3]);
    CHECK(ns_write_file_atomic(csv_in, "Item,Qty\nApple,12\nPear,30\n", 26), "write csv_in");

    char *c1[] = {(char *)bin, "convert", csv_in, xlsx_mid, NULL};
    rc = run_cli(bin, c1, &out, &err);
    CHECK(rc == 0, "convert csv->xlsx rc=%d err=%s", rc, nsb_cstr(&err));
    nsb_clear(&out); nsb_clear(&err);

    char *c2[] = {(char *)bin, "recalc", xlsx_mid, xlsx_rec, NULL};
    rc = run_cli(bin, c2, &out, &err);
    CHECK(rc == 0, "recalc xlsx rc=%d err=%s", rc, nsb_cstr(&err));
    nsb_clear(&out); nsb_clear(&err);

    char *c3[] = {(char *)bin, "convert", xlsx_rec, csv_out, NULL};
    rc = run_cli(bin, c3, &out, &err);
    CHECK(rc == 0, "convert xlsx->csv rc=%d err=%s", rc, nsb_cstr(&err));
    size_t clen = 0;
    char *cdata = ns_read_file(csv_out, &clen);
    CHECK(cdata != NULL && strstr(cdata, "Apple,12") != NULL && strstr(cdata, "Pear,30") != NULL, "csv roundtrip content");
    free(cdata);

    unlink(csv_in); unlink(xlsx_mid); unlink(xlsx_rec); unlink(csv_out);
    nsb_free(&out); nsb_free(&err);
}

static void test_http_server(const char *bin)
{
    unsigned char rnd[4] = {0};
    ns_os_random_bytes(rnd, sizeof rnd);
    char tmpdir[128];
    snprintf(tmpdir, sizeof tmpdir, "/tmp/ns-http-test-%02x%02x%02x%02x", rnd[0], rnd[1], rnd[2], rnd[3]);
    CHECK(mkdir(tmpdir, 0700) == 0, "mkdir tmpdir");

    int op[2];
    if (pipe(op) != 0) { CHECK(false, "pipe failed"); rmdir(tmpdir); return; }
    pid_t pid = fork();
    if (pid == 0) {
        setenv("TMPDIR", tmpdir, 1);
        dup2(op[1], STDOUT_FILENO);
        close(op[0]);
        close(op[1]);
        char *args[] = {(char *)bin, "--port", "0", "--no-browser", NULL};
        execv(bin, args);
        _exit(127);
    }
    close(op[1]);

    /* Read startup banner containing http://127.0.0.1:<port>/#token=<64-hex>. */
    char banner[1024];
    size_t blen = 0;
    while (blen + 1 < sizeof banner) {
        ssize_t n = read(op[0], banner + blen, sizeof banner - 1 - blen);
        if (n <= 0) break;
        blen += (size_t)n;
        banner[blen] = 0;
        if (strstr(banner, "Press Ctrl+C")) break;
    }
    close(op[0]);

    int port = 0;
    char token[65] = {0};
    const char *u = strstr(banner, "http://127.0.0.1:");
    if (u) {
        port = atoi(u + 17);
        const char *tk = strstr(u, "#token=");
        if (tk && strlen(tk + 7) >= 64) memcpy(token, tk + 7, 64);
    }
    CHECK(port > 0 && strlen(token) == 64, "parsed server port=%d token_len=%zu", port, strlen(token));
    if (port <= 0 || strlen(token) != 64) {
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        return;
    }

    NsBuf req = {0}, resp = {0};

    /* 1. Static GET / returns HTML with security headers */
    nsb_printf(&req, "GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", port);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 200, "GET / status=%d", resp_status(&resp));
    CHECK(strstr(nsb_cstr(&resp), "Content-Security-Policy:") != NULL, "CSP header");
    CHECK(strstr(nsb_cstr(&resp), "X-Frame-Options: DENY") != NULL, "X-Frame-Options header");
    CHECK(strstr(nsb_cstr(&resp), "X-Content-Type-Options: nosniff") != NULL, "nosniff header");
    CHECK(strstr(nsb_cstr(&resp), "Cache-Control: no-store") != NULL, "no-store header");
    nsb_clear(&req); nsb_clear(&resp);

    /* 2. DNS rebinding guard: unexpected Host -> 421 */
    nsb_printf(&req, "GET / HTTP/1.1\r\nHost: evil.example:%d\r\nConnection: close\r\n\r\n", port);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 421, "bad Host -> 421 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    /* 3. Cross-origin guard -> 403 */
    nsb_printf(&req, "POST /api/state HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nOrigin: https://evil.example\r\nX-NS-Token: %s\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 403, "bad Origin -> 403 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    /* 4. Missing token -> 401 */
    nsb_printf(&req, "POST /api/state HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}", port);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 401, "missing token -> 401 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    /* 5. Duplicate Content-Length -> 400 */
    nsb_printf(&req, "POST /api/state HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Length: 2\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 400, "dup Content-Length -> 400 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    /* 6. Malformed Content-Length -> 400 */
    nsb_printf(&req, "POST /api/state HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Length: abc\r\nConnection: close\r\n\r\n{}", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 400, "bad Content-Length -> 400 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    /* 7. Valid POST /api/set + /api/download?format=csv and ?format=xlsx */
    const char *set_body = "{\"r\":0,\"c\":0,\"text\":\"=6*7\"}";
    nsb_printf(&req, "POST /api/set HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
               port, token, strlen(set_body), set_body);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 200 && strstr(nsb_cstr(&resp), "\"ok\":true") != NULL, "POST /api/set");
    nsb_clear(&req); nsb_clear(&resp);

    nsb_printf(&req, "POST /api/download?format=csv HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 200, "download csv status=%d", resp_status(&resp));
    size_t csv_len = 0;
    const char *csv_b = resp_body(&resp, &csv_len);
    CHECK(csv_b != NULL && csv_len >= 2 && memcmp(csv_b, "42", 2) == 0, "download csv body");
    nsb_clear(&req); nsb_clear(&resp);

    nsb_printf(&req, "POST /api/download?format=xlsx HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 200, "download xlsx status=%d", resp_status(&resp));
    size_t xlen = 0;
    const char *xb = resp_body(&resp, &xlen);
    CHECK(xb != NULL && xlen > 64 && memcmp(xb, "PK\x03\x04", 4) == 0, "download xlsx PK signature");
    nsb_clear(&req); nsb_clear(&resp);

    /* 8. Download format header-injection and %00 NUL-injection attempts -> 400 */
    nsb_printf(&req, "POST /api/download?format=xlsx%%0d%%0aX-Injected:1 HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 400, "CRLF format injection -> 400 got=%d", resp_status(&resp));
    CHECK(strstr(nsb_cstr(&resp), "X-Injected:") == NULL, "no injected header");
    nsb_clear(&req); nsb_clear(&resp);

    nsb_printf(&req, "POST /api/download?format=csv%%00evil HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 400, "NUL format injection -> 400 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    /* 8b. HTTP framing/header hardening: missing Host, duplicate Host, space before ':', bad HTTP version */
    nsb_printf(&req, "GET / HTTP/1.1\r\nConnection: close\r\n\r\n");
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 400, "missing Host -> 400 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    nsb_printf(&req, "GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", port, port);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 400, "duplicate Host -> 400 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    nsb_printf(&req, "POST /api/state HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nTransfer-Encoding : chunked\r\nConnection: close\r\n\r\n", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 400, "space before colon -> 400 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    nsb_printf(&req, "GET / HTTP/1.9\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", port);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 400, "bad HTTP version -> 400 got=%d", resp_status(&resp));
    nsb_clear(&req); nsb_clear(&resp);

    /* 9. Clean shutdown via /api/quit */
    nsb_printf(&req, "POST /api/quit HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", port, token);
    CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 200, "POST /api/quit");
    nsb_free(&req); nsb_free(&resp);

    int st = 0;
    waitpid(pid, &st, 0);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "server clean exit status=%d", WIFEXITED(st) ? WEXITSTATUS(st) : -1);

    /* Verify private (0600) recovery workbook written on dirty shutdown and clean up tmpdir. */
    DIR *d = opendir(tmpdir);
    bool found_rec = false, mode_ok = false;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strncmp(de->d_name, "native-sheet-recovered-", 23) == 0) {
                char full[512];
                snprintf(full, sizeof full, "%s/%s", tmpdir, de->d_name);
                struct stat fs;
                if (stat(full, &fs) == 0) {
                    found_rec = fs.st_size > 64;
                    mode_ok = (fs.st_mode & 0777) == 0600;
                }
                unlink(full);
            }
        }
        closedir(d);
    }
    rmdir(tmpdir);
    CHECK(found_rec && mode_ok, "recovery file created with 0600 permissions");
}

static void test_ui_dir_symlink_guard(const char *bin)
{
    unsigned char rnd[4] = {0};
    ns_os_random_bytes(rnd, sizeof rnd);
    char uidir[128], okfile[192], linkfile[192], secret[192];
    snprintf(uidir, sizeof uidir, "/tmp/ns-uidir-%02x%02x%02x%02x", rnd[0], rnd[1], rnd[2], rnd[3]);
    snprintf(secret, sizeof secret, "/tmp/ns-secret-%02x%02x%02x%02x.txt", rnd[0], rnd[1], rnd[2], rnd[3]);
    snprintf(okfile, sizeof okfile, "%s/index.html", uidir);
    snprintf(linkfile, sizeof linkfile, "%s/escape.txt", uidir);
    CHECK(mkdir(uidir, 0700) == 0, "mkdir uidir");
    CHECK(ns_write_file_atomic(okfile, "<html>ok</html>", 15), "write okfile");
    CHECK(ns_write_file_atomic(secret, "TOPSECRET", 9), "write secret");
    CHECK(symlink(secret, linkfile) == 0, "create escaping symlink");

    int op[2];
    if (pipe(op) != 0) { CHECK(false, "pipe failed"); goto cleanup; }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(op[1], STDOUT_FILENO);
        close(op[0]); close(op[1]);
        char *args[] = {(char *)bin, "--port", "0", "--no-browser", "--ui-dir", uidir, NULL};
        execv(bin, args);
        _exit(127);
    }
    close(op[1]);

    char banner[1024];
    size_t blen = 0;
    while (blen + 1 < sizeof banner) {
        ssize_t n = read(op[0], banner + blen, sizeof banner - 1 - blen);
        if (n <= 0) break;
        blen += (size_t)n;
        banner[blen] = 0;
        if (strstr(banner, "Press Ctrl+C")) break;
    }
    close(op[0]);

    int port = 0;
    char token[65] = {0};
    const char *u = strstr(banner, "http://127.0.0.1:");
    if (u) {
        port = atoi(u + 17);
        const char *tk = strstr(u, "#token=");
        if (tk && strlen(tk + 7) >= 64) memcpy(token, tk + 7, 64);
    }
    CHECK(port > 0 && strlen(token) == 64, "ui-dir server started port=%d", port);
    if (port > 0 && strlen(token) == 64) {
        NsBuf req = {0}, resp = {0};
        nsb_printf(&req, "GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", port);
        CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 200 && strstr(nsb_cstr(&resp), "<html>ok</html>") != NULL, "ui-dir serves local file");
        nsb_clear(&req); nsb_clear(&resp);

        nsb_printf(&req, "GET /escape.txt HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", port);
        CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 404 && strstr(nsb_cstr(&resp), "TOPSECRET") == NULL, "ui-dir blocks symlink escape -> 404 got=%d", resp_status(&resp));
        nsb_clear(&req); nsb_clear(&resp);

        nsb_printf(&req, "POST /api/quit HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-NS-Token: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", port, token);
        CHECK(http_raw(port, req.data, req.len, &resp) && resp_status(&resp) == 200, "ui-dir server quit");
        nsb_free(&req); nsb_free(&resp);
    } else {
        kill(pid, SIGTERM);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "ui-dir server clean exit");

cleanup:
    unlink(linkfile);
    unlink(okfile);
    unlink(secret);
    rmdir(uidir);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s PATH_TO_NATIVE_SHEET\n", argv[0]);
        return 2;
    }
    test_cli(argv[1]);
    test_http_server(argv[1]);
    test_ui_dir_symlink_guard(argv[1]);
    printf("cli_http: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
