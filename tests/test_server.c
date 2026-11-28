/* Local server tests: the request policy (Host, Origin, token, methods,
 * paths) through ns_server_handle, and on POSIX systems the HTTP parser
 * over a real loopback socket. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "ns_app.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

static int g_fail, g_pass;

#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (cond) g_pass++;                                           \
        else {                                                        \
            g_fail++;                                                 \
            fprintf(stderr, "%s:%d: ", __FILE__, __LINE__);           \
            fprintf(stderr, __VA_ARGS__);                             \
            fputc('\n', stderr);                                      \
        }                                                             \
    } while (0)

/* The executable embeds the real UI; the tests use one small page. */
static const unsigned char kPage[] = "<!doctype html><title>t</title>";
static const NsAsset kAsset = {"index.html", "text/html; charset=utf-8", kPage, sizeof kPage - 1};
const NsAsset *ns_asset_find(const char *path) { return strcmp(path, "index.html") ? NULL : &kAsset; }

typedef struct {
    const char *method, *path, *host, *origin, *token, *body;
} Req;

static int run(NsServer *sv, Req q, NsResponse *out)
{
    NsHttpRequest r;
    memset(&r, 0, sizeof r);
    snprintf(r.method, sizeof r.method, "%s", q.method);
    snprintf(r.path, sizeof r.path, "%s", q.path);
    snprintf(r.host, sizeof r.host, "%s", q.host ? q.host : "127.0.0.1:5555");
    snprintf(r.origin, sizeof r.origin, "%s", q.origin ? q.origin : "");
    snprintf(r.token, sizeof r.token, "%s", q.token ? q.token : "");
    r.body = q.body ? q.body : "";
    r.body_len = strlen(r.body);
    memset(out, 0, sizeof *out);
    ns_server_handle(sv, &r, out);
    return out->status;
}

static void test_policy(void)
{
    volatile int stop = 0;
    NsApp *app = ns_app_new();
    NsServer sv = {app, 5555, NULL, &stop};
    const char *tok = app->token;
    NsResponse r;

    CHECK(run(&sv, (Req){"GET", "/", NULL, NULL, NULL, NULL}, &r) == 200 && !strncmp(r.ctype, "text/html", 9), "index served");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/", "localhost:5555", NULL, NULL, NULL}, &r) == 200, "localhost host accepted");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/", "[::1]:5555", NULL, NULL, NULL}, &r) == 200, "IPv6 loopback host accepted");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/", "evil.example.com:5555", NULL, NULL, NULL}, &r) == 421, "foreign Host rejected (DNS rebinding)");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/", "127.0.0.1:6666", NULL, NULL, NULL}, &r) == 421, "wrong port in Host rejected");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/", "", NULL, NULL, NULL}, &r) == 421, "missing Host rejected");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/../ns_main.c", NULL, NULL, NULL, NULL}, &r) == 404, "parent path rejected");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/js/../index.html", NULL, NULL, NULL, NULL}, &r) == 404, "dot segments rejected");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/a\\b", NULL, NULL, NULL, NULL}, &r) == 404, "backslash rejected");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"POST", "/", NULL, NULL, NULL, NULL}, &r) == 405, "POST to a page rejected");
    nsb_free(&r.body);

    CHECK(run(&sv, (Req){"POST", "/api/state", NULL, NULL, NULL, "{}"}, &r) == 401, "API without token rejected");
    nsb_free(&r.body);
    char wrong[80];
    snprintf(wrong, sizeof wrong, "%s", tok);
    wrong[0] = wrong[0] == 'a' ? 'b' : 'a';
    CHECK(run(&sv, (Req){"POST", "/api/state", NULL, NULL, wrong, "{}"}, &r) == 401, "API with wrong token rejected");
    nsb_free(&r.body);
    char shortened[80];
    snprintf(shortened, sizeof shortened, "%.*s", 63, tok);
    CHECK(run(&sv, (Req){"POST", "/api/state", NULL, NULL, shortened, "{}"}, &r) == 401, "API with token prefix rejected");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"POST", "/api/state", NULL, "http://evil.example.com", tok, "{}"}, &r) == 403, "cross-origin request rejected");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"POST", "/api/state", NULL, "http://127.0.0.1:5555", tok, "{}"}, &r) == 200 && strstr(r.body.data, "\"ok\":true"), "same-origin API call allowed");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"GET", "/api/state", NULL, NULL, tok, NULL}, &r) == 405, "API needs POST");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"POST", "/api/nosuch", NULL, NULL, tok, "{}"}, &r) == 404, "unknown command");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"POST", "/api/set", NULL, NULL, tok, "[1,2]"}, &r) == 400, "non-object body rejected");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"POST", "/api/set", NULL, NULL, tok, "{\"r\":0,\"c\":0,\"text\":\"=1+1\"}"}, &r) == 200, "set through the handler");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"POST", "/api/download", NULL, NULL, tok, ""}, &r) == 200 && r.body.len > 4 && r.body.data[0] == 'P' && strstr(r.disposition, ".xlsx"), "download returns an xlsx attachment");
    nsb_free(&r.body);
    CHECK(run(&sv, (Req){"POST", "/api/quit", NULL, NULL, tok, ""}, &r) == 200 && stop == 1, "quit stops the server");
    nsb_free(&r.body);
    ns_app_free(app);
}

#ifndef _WIN32
static int g_port;

static void serve_child(int fd)
{
    volatile int stop = 0;
    NsApp *app = ns_app_new();
    snprintf(app->token, sizeof app->token, "%064d", 7);
    NsServer sv = {app, g_port, NULL, &stop};
    ns_http_serve(fd, ns_server_handle, NULL, &sv, &stop);
    ns_app_free(app);
    _exit(0);
}

/* Sends raw bytes on a new connection and returns the response text. */
static char *exchange(const char *raw, size_t len)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)g_port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { close(s); return ns_strdup(""); }
    size_t off = 0;
    while (off < len) {
        ssize_t w = send(s, raw + off, len - off, 0);
        if (w <= 0) break;
        off += (size_t)w;
    }
    shutdown(s, SHUT_WR);
    NsBuf out = {0};
    char buf[4096];
    ssize_t r;
    while ((r = recv(s, buf, sizeof buf, 0)) > 0) nsb_put(&out, buf, (size_t)r);
    close(s);
    char *res = nsb_detach(&out);
    return res ? res : ns_strdup("");
}

static void test_socket(void)
{
    char err[200];
    int fd = ns_http_listen("127.0.0.1", 0, &g_port, err, sizeof err);
    CHECK(fd >= 0, "listen: %s", err);
    if (fd < 0) return;
    pid_t pid = fork();
    if (pid == 0) serve_child(fd);
    close(fd);
    char host[64];
    snprintf(host, sizeof host, "127.0.0.1:%d", g_port);
    char req[1024];
    snprintf(req, sizeof req, "GET / HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", host);
    char *r = exchange(req, strlen(req));
    CHECK(!strncmp(r, "HTTP/1.1 200", 12), "GET over a socket: %.40s", r);
    CHECK(strstr(r, "Content-Security-Policy: default-src 'none'") != NULL, "CSP header on the page");
    CHECK(strstr(r, "X-Frame-Options: DENY") && strstr(r, "X-Content-Type-Options: nosniff"), "hardening headers");
    free(r);
    /* Two pipelined requests on one keep-alive connection. */
    snprintf(req, sizeof req, "GET / HTTP/1.1\r\nHost: %s\r\n\r\nGET / HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", host, host);
    r = exchange(req, strlen(req));
    const char *second = strstr(r + 1, "HTTP/1.1 200");
    CHECK(!strncmp(r, "HTTP/1.1 200", 12) && second != NULL, "keep-alive pipelining");
    free(r);
    snprintf(req, sizeof req, "GARBAGE\r\n\r\n");
    r = exchange(req, strlen(req));
    CHECK(!strncmp(r, "HTTP/1.1 400", 12), "malformed request: %.40s", r);
    free(r);
    snprintf(req, sizeof req, "POST /api/state HTTP/1.1\r\nHost: %s\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", host);
    r = exchange(req, strlen(req));
    CHECK(!strncmp(r, "HTTP/1.1 411", 12), "chunked body refused: %.40s", r);
    free(r);
    snprintf(req, sizeof req, "POST /api/state HTTP/1.1\r\nHost: %s\r\nContent-Length: 999999999999\r\n\r\n", host);
    r = exchange(req, strlen(req));
    CHECK(!strncmp(r, "HTTP/1.1 413", 12), "oversized body refused: %.40s", r);
    free(r);
    /* An endless header is cut off. */
    NsBuf big = {0};
    nsb_printf(&big, "GET / HTTP/1.1\r\nHost: %s\r\nX-Pad: ", host);
    for (int i = 0; i < 40000; i++) nsb_putc(&big, 'a');
    r = exchange(big.data, big.len);
    CHECK(!strncmp(r, "HTTP/1.1 431", 12), "header too large: %.40s", r);
    free(r);
    nsb_free(&big);
    snprintf(req, sizeof req, "GET /%%2e%%2e/secret HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", host);
    r = exchange(req, strlen(req));
    CHECK(!strncmp(r, "HTTP/1.1 404", 12), "encoded dot segments refused: %.40s", r);
    free(r);
    snprintf(req, sizeof req, "GET /%%00 HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", host);
    r = exchange(req, strlen(req));
    CHECK(!strncmp(r, "HTTP/1.1 400", 12), "encoded NUL refused: %.40s", r);
    free(r);
    /* An authenticated API call over the socket. */
    char tok[70];
    snprintf(tok, sizeof tok, "%064d", 7);
    snprintf(req, sizeof req, "POST /api/state HTTP/1.1\r\nHost: %s\r\nX-NS-Token: %s\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}", host, tok);
    r = exchange(req, strlen(req));
    CHECK(!strncmp(r, "HTTP/1.1 200", 12) && strstr(r, "\"title\""), "API over a socket");
    free(r);
    /* Stop the server. */
    snprintf(req, sizeof req, "POST /api/quit HTTP/1.1\r\nHost: %s\r\nX-NS-Token: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", host, tok);
    free(exchange(req, strlen(req)));
    int status = 0;
    for (int i = 0; i < 50; i++) {
        if (waitpid(pid, &status, WNOHANG) == pid) { pid = 0; break; }
        struct timespec ts = {0, 20000000};
        nanosleep(&ts, NULL);
    }
    CHECK(pid == 0, "server exits after quit");
    if (pid) { kill(pid, SIGKILL); waitpid(pid, &status, 0); }
}
#endif

int main(void)
{
    ns_random_seed_os();
    test_policy();
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
    test_socket();
#endif
    printf("server: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
