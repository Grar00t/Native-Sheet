/* Minimal HTTP/1.1 server for the local user interface. Single-threaded:
 * one select() loop multiplexes non-blocking connections, so an idle or
 * slow socket never blocks other requests. Requests are handled in full
 * (no chunked transfer encoding); bodies are limited to NS_HTTP_MAX_BODY. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#else
#define WIN32_LEAN_AND_MEAN
#endif
#include "ns_app.h"

#include <ctype.h>
#include <errno.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define SOCK_BAD INVALID_SOCKET
#define sock_close closesocket
#define sock_errno WSAGetLastError()
#define WOULD_BLOCK(e) ((e) == WSAEWOULDBLOCK)
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define SOCK_BAD (-1)
#define sock_close close
#define sock_errno errno
#define WOULD_BLOCK(e) ((e) == EAGAIN || (e) == EWOULDBLOCK)
#endif

#define NS_HTTP_MAX_HEADER (32u << 10)
#define NS_HTTP_MAX_BODY   (256u << 20)
#define NS_HTTP_MAX_CONN   64
#define NS_HTTP_IDLE_SECS  60

typedef struct {
    sock_t   fd;
    NsBuf    in;
    NsBuf    out;
    size_t   out_pos;
    size_t   header_len; /* 0 until the header is complete */
    size_t   body_len;
    bool     keep_alive;
    bool     closing;
    double   last;
} Conn;

static bool g_net_ready;

static bool net_init(char *err, size_t errlen)
{
    if (g_net_ready) return true;
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { snprintf(err, errlen, "cannot initialise networking"); return false; }
#else
    (void)err;
    (void)errlen;
#endif
    g_net_ready = true;
    return true;
}

static void set_nonblocking(sock_t fd)
{
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(fd, FIONBIO, &on);
#else
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
#endif
}

int ns_http_listen(const char *host, int port, int *bound_port, char *err, size_t errlen)
{
    if (!net_init(err, errlen)) return -1;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICHOST | AI_PASSIVE;
    char pbuf[16];
    snprintf(pbuf, sizeof pbuf, "%d", port);
    if (getaddrinfo(host, pbuf, &hints, &res) != 0 || !res) {
        snprintf(err, errlen, "\"%s\" is not a numeric IP address", host);
        return -1;
    }
    sock_t fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd == SOCK_BAD) { freeaddrinfo(res); snprintf(err, errlen, "cannot create a socket"); return -1; }
#ifndef _WIN32
    if (fd >= FD_SETSIZE) { freeaddrinfo(res); sock_close(fd); snprintf(err, errlen, "file descriptor exceeds select limit"); return -1; }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#else
    BOOL excl = TRUE;
    setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
#endif
    if (bind(fd, res->ai_addr, (int)res->ai_addrlen) != 0) {
        snprintf(err, errlen, "cannot listen on %s:%d (is the port in use?)", host, port);
        freeaddrinfo(res);
        sock_close(fd);
        return -1;
    }
    freeaddrinfo(res);
    if (listen(fd, 32) != 0) { snprintf(err, errlen, "listen failed"); sock_close(fd); return -1; }
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    if (getsockname(fd, (struct sockaddr *)&ss, &sl) == 0) {
        if (ss.ss_family == AF_INET) *bound_port = ntohs(((struct sockaddr_in *)&ss)->sin_port);
        else *bound_port = ntohs(((struct sockaddr_in6 *)&ss)->sin6_port);
    } else *bound_port = port;
    set_nonblocking(fd);
    return (int)fd;
}

/* ---- request parsing ---- */

static bool headers_well_formed(const char *hdr, size_t len)
{
    const char *p = hdr, *end = hdr + len;
    /* Skip the request line. */
    while (p < end && *p != '\n') p++;
    while (p < end) {
        p++;
        const char *line = p;
        while (p < end && *p != '\n') p++;
        size_t ll = (size_t)(p - line);
        if (ll && line[ll - 1] == '\r') ll--;
        if (ll == 0) break; /* terminating blank line */
        const char *colon = memchr(line, ':', ll);
        if (!colon || colon == line) return false;
        /* RFC 9112 §5.1: no whitespace or control chars in field-name before ':'. */
        for (const char *q = line; q < colon; q++) {
            unsigned char ch = (unsigned char)*q;
            if (ch <= 0x20 || ch >= 0x7f) return false;
        }
    }
    return true;
}

static size_t header_count(const char *hdr, size_t len, const char *name)
{
    size_t nl = strlen(name), count = 0;
    const char *p = hdr, *end = hdr + len;
    while (p < end && *p != '\n') p++;
    while (p < end) {
        p++;
        const char *line = p;
        while (p < end && *p != '\n') p++;
        size_t ll = (size_t)(p - line);
        if (ll && line[ll - 1] == '\r') ll--;
        if (ll > nl && line[nl] == ':' && ns_strcasecmp_n(line, nl, name, nl) == 0) count++;
    }
    return count;
}

static bool header_value(const char *hdr, size_t len, const char *name, char *out, size_t cap)
{
    size_t nl = strlen(name);
    const char *p = hdr, *end = hdr + len;
    /* Skip the request line. */
    while (p < end && *p != '\n') p++;
    while (p < end) {
        p++;
        const char *line = p;
        while (p < end && *p != '\n') p++;
        size_t ll = (size_t)(p - line);
        if (ll && line[ll - 1] == '\r') ll--;
        if (ll > nl && line[nl] == ':' && ns_strcasecmp_n(line, nl, name, nl) == 0) {
            const char *v = line + nl + 1;
            size_t vl = ll - nl - 1;
            while (vl && (*v == ' ' || *v == '\t')) { v++; vl--; }
            while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
            if (vl >= cap) {
                if (cap) out[0] = 0;
                return false;
            }
            memcpy(out, v, vl);
            out[vl] = 0;
            return true;
        }
    }
    if (cap) out[0] = 0;
    return false;
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Percent-decodes a path; rejects NUL and malformed escapes. */
static bool url_decode(const char *s, size_t len, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '%') {
            if (i + 2 >= len) return false;
            int a = hexv(s[i + 1]), b = hexv(s[i + 2]);
            if (a < 0 || b < 0) return false;
            ch = (char)(a * 16 + b);
            if (!ch) return false;
            i += 2;
        }
        if (o + 1 >= cap) return false;
        out[o++] = ch;
    }
    out[o] = 0;
    return true;
}

static bool parse_request(Conn *c, NsHttpRequest *req, int *status)
{
    memset(req, 0, sizeof *req);
    const char *h = c->in.data;
    size_t hl = c->header_len;
    const char *nl = memchr(h, '\n', hl);
    if (!nl) { *status = 400; return false; }
    size_t rll = (size_t)(nl - h);
    if (rll && h[rll - 1] == '\r') rll--;
    const char *sp1 = memchr(h, ' ', rll);
    if (!sp1 || sp1 == h || sp1 - h >= (long)sizeof req->method) { *status = 400; return false; }
    memcpy(req->method, h, (size_t)(sp1 - h));
    const char *target = sp1 + 1;
    const char *sp2 = memchr(target, ' ', rll - (size_t)(target - h));
    if (!sp2 || sp2 == target) { *status = 400; return false; }
    const char *ver = sp2 + 1;
    size_t vlen = rll - (size_t)(ver - h);
    if (vlen != 8 || strncmp(ver, "HTTP/1.", 7) != 0 || (ver[7] != '0' && ver[7] != '1')) { *status = 400; return false; }
    const char *q = memchr(target, '?', (size_t)(sp2 - target));
    size_t plen = (size_t)((q ? q : sp2) - target);
    if (!url_decode(target, plen, req->path, sizeof req->path)) { *status = 400; return false; }
    if (q) {
        size_t ql = (size_t)(sp2 - q - 1);
        if (ql >= sizeof req->query) { *status = 414; return false; }
        memcpy(req->query, q + 1, ql);
        req->query[ql] = 0;
    }
    if (header_count(h, hl, "Host") != 1) { *status = 400; return false; }
    if (!header_value(h, hl, "Host", req->host, sizeof req->host)) { *status = 400; return false; }
    if (header_count(h, hl, "Origin") > 1) { *status = 400; return false; }
    if (header_count(h, hl, "Origin") == 1 && !header_value(h, hl, "Origin", req->origin, sizeof req->origin)) { *status = 400; return false; }
    header_value(h, hl, "X-NS-Token", req->token, sizeof req->token);
    header_value(h, hl, "Content-Type", req->ctype, sizeof req->ctype);
    req->body = c->in.data + c->header_len;
    req->body_len = c->body_len;
    return true;
}

/* ---- responses ---- */

static const char *reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 421: return "Misdirected Request";
    case 423: return "Locked";
    case 431: return "Request Header Fields Too Large";
    case 501: return "Not Implemented";
    default: return "Error";
    }
}

static void write_response(Conn *c, NsResponse *r)
{
    NsBuf *o = &c->out;
    nsb_clear(o);
    c->out_pos = 0;
    int status = r->status ? r->status : 200;
    nsb_printf(o, "HTTP/1.1 %d %s\r\n", status, reason(status));
    const char *ct = r->ctype ? r->ctype : "application/octet-stream";
    nsb_printf(o, "Content-Type: %s\r\n", ct);
    nsb_printf(o, "Content-Length: %zu\r\n", r->body.len);
    nsb_puts(o, "X-Content-Type-Options: nosniff\r\n"
                "Referrer-Policy: no-referrer\r\n"
                "X-Frame-Options: DENY\r\n"
                "Cross-Origin-Opener-Policy: same-origin\r\n"
                "Cross-Origin-Resource-Policy: same-origin\r\n"
                "Permissions-Policy: camera=(), microphone=(), geolocation=(), payment=(), usb=()\r\n");
    if (!strncmp(ct, "text/html", 9))
        nsb_puts(o, "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; "
                    "img-src 'self' data: blob:; connect-src 'self'; font-src 'self'; frame-ancestors 'none'; "
                    "base-uri 'none'; form-action 'none'\r\n");
    nsb_puts(o, "Cache-Control: no-store\r\n");
    if (r->disposition[0]) nsb_printf(o, "Content-Disposition: %s\r\n", r->disposition);
    nsb_printf(o, "Connection: %s\r\n\r\n", c->keep_alive ? "keep-alive" : "close");
    nsb_put(o, r->body.data, r->body.len);
}

static void simple_error(Conn *c, int status, const char *msg)
{
    NsResponse r;
    memset(&r, 0, sizeof r);
    r.status = status;
    r.ctype = "application/json; charset=utf-8";
    nsb_puts(&r.body, "{\"ok\":false,\"error\":");
    nj_write_cstr(&r.body, msg);
    nsb_putc(&r.body, '}');
    c->keep_alive = false;
    write_response(c, &r);
    nsb_free(&r.body);
    c->closing = true;
}

/* Returns true when a full request is buffered. */
static bool request_ready(Conn *c)
{
    if (!c->header_len) {
        const char *end = NULL;
        for (size_t i = 3; i < c->in.len; i++)
            if (c->in.data[i] == '\n' && c->in.data[i - 1] == '\r' && c->in.data[i - 2] == '\n' && c->in.data[i - 3] == '\r') {
                end = c->in.data + i + 1;
                break;
            }
        if (!end) {
            if (c->in.len > NS_HTTP_MAX_HEADER) simple_error(c, 431, "request header too large");
            return false;
        }
        c->header_len = (size_t)(end - c->in.data);
        if (c->header_len > NS_HTTP_MAX_HEADER) {
            simple_error(c, 431, "request header too large");
            return false;
        }
        if (!headers_well_formed(c->in.data, c->header_len)) {
            simple_error(c, 400, "malformed request headers");
            return false;
        }
        char v[64];
        if (header_count(c->in.data, c->header_len, "Transfer-Encoding") > 0) {
            simple_error(c, 501, "chunked request bodies are not supported");
            return false;
        }
        c->body_len = 0;
        size_t cl_count = header_count(c->in.data, c->header_len, "Content-Length");
        if (cl_count > 1) { simple_error(c, 400, "duplicate Content-Length header"); return false; }
        if (cl_count == 1) {
            if (!header_value(c->in.data, c->header_len, "Content-Length", v, sizeof v) || !v[0]) {
                simple_error(c, 400, "invalid Content-Length header");
                return false;
            }
            for (const char *p = v; *p; p++) {
                if (!isdigit((unsigned char)*p)) { simple_error(c, 400, "invalid Content-Length header"); return false; }
            }
            errno = 0;
            char *e;
            unsigned long long n = strtoull(v, &e, 10);
            if (errno == ERANGE || *e) { simple_error(c, 413, "request body too large"); return false; }
            if (n > NS_HTTP_MAX_BODY) { simple_error(c, 413, "request body too large"); return false; }
            c->body_len = (size_t)n;
        }
        c->keep_alive = true;
        if (header_value(c->in.data, c->header_len, "Connection", v, sizeof v) && !ns_stricmp(v, "close")) c->keep_alive = false;
        /* HTTP/1.0 closes unless asked otherwise. */
        const char *nl = memchr(c->in.data, '\n', c->header_len);
        if (nl) {
            size_t rll = (size_t)(nl - c->in.data);
            if (rll && c->in.data[rll - 1] == '\r') rll--;
            if (rll >= 8 && !strncmp(c->in.data + rll - 8, "HTTP/1.0", 8)) c->keep_alive = false;
        }
    }
    if (c->in.len > c->header_len + c->body_len + NS_HTTP_MAX_HEADER) {
        simple_error(c, 413, "request body too large");
        return false;
    }
    return c->in.len >= c->header_len + c->body_len;
}

static void conn_reset(Conn *c)
{
    size_t used = c->header_len + c->body_len;
    if (used < c->in.len) {
        memmove(c->in.data, c->in.data + used, c->in.len - used);
        c->in.len -= used;
    } else {
        nsb_clear(&c->in);
    }
    c->header_len = 0;
    c->body_len = 0;
    nsb_clear(&c->out);
    c->out_pos = 0;
}

static void conn_free(Conn *c)
{
    sock_close(c->fd);
    nsb_free(&c->in);
    nsb_free(&c->out);
    memset(c, 0, sizeof *c);
    c->fd = SOCK_BAD;
}

void ns_http_serve(int lfd, NsHttpHandler handler, NsHttpIdle idle, void *ctx, volatile int *stop)
{
    sock_t listener = (sock_t)lfd;
    Conn conns[NS_HTTP_MAX_CONN];
    for (int i = 0; i < NS_HTTP_MAX_CONN; i++) { memset(&conns[i], 0, sizeof conns[i]); conns[i].fd = SOCK_BAD; }
    char buf[65536];
    while (!*stop) {
        fd_set rd, wr;
        FD_ZERO(&rd);
        FD_ZERO(&wr);
        FD_SET(listener, &rd);
        sock_t maxfd = listener;
        for (int i = 0; i < NS_HTTP_MAX_CONN; i++) {
            Conn *c = &conns[i];
            if (c->fd == SOCK_BAD) continue;
            if (c->out.len > c->out_pos) FD_SET(c->fd, &wr);
            else FD_SET(c->fd, &rd);
            if (c->fd > maxfd) maxfd = c->fd;
        }
        struct timeval tv = {0, 250000};
        int n = select((int)maxfd + 1, &rd, &wr, NULL, &tv);
        double now = ns_unix_time();
        if (idle) idle(ctx);
        if (n < 0) {
#ifndef _WIN32
            if (errno == EINTR) continue;
#endif
            break;
        }
        if (n > 0 && FD_ISSET(listener, &rd)) {
            for (;;) {
                sock_t fd = accept(listener, NULL, NULL);
                if (fd == SOCK_BAD) break;
#ifndef _WIN32
                if (fd >= FD_SETSIZE) { sock_close(fd); continue; }
#endif
                int slot = -1;
                for (int i = 0; i < NS_HTTP_MAX_CONN; i++) if (conns[i].fd == SOCK_BAD) { slot = i; break; }
                if (slot < 0) { sock_close(fd); continue; }
                set_nonblocking(fd);
#ifndef _WIN32
                int one = 1;
                setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
#endif
                conns[slot].fd = fd;
                conns[slot].last = now;
            }
        }
        for (int i = 0; i < NS_HTTP_MAX_CONN; i++) {
            Conn *c = &conns[i];
            if (c->fd == SOCK_BAD) continue;
            if (n > 0 && FD_ISSET(c->fd, &wr)) {
                long w = (long)send(c->fd, c->out.data + c->out_pos, (int)NS_MIN(c->out.len - c->out_pos, (size_t)1 << 30), 0);
                if (w < 0 && !WOULD_BLOCK(sock_errno)) { conn_free(c); continue; }
                if (w > 0) { c->out_pos += (size_t)w; c->last = now; }
                if (c->out_pos >= c->out.len) {
                    if (c->closing || !c->keep_alive) { conn_free(c); continue; }
                    conn_reset(c);
                    /* A pipelined request may already be buffered. */
                    if (c->in.len && request_ready(c)) goto handle;
                }
                continue;
            }
            if (n > 0 && FD_ISSET(c->fd, &rd)) {
                long r = (long)recv(c->fd, buf, sizeof buf, 0);
                if (r == 0 || (r < 0 && !WOULD_BLOCK(sock_errno))) { conn_free(c); continue; }
                if (r > 0) {
                    nsb_put(&c->in, buf, (size_t)r);
                    c->last = now;
                }
                if (!request_ready(c)) continue;
            handle:
                if (c->closing) continue;
                {
                    NsHttpRequest req;
                    int status = 400;
                    if (!parse_request(c, &req, &status)) { simple_error(c, status, "malformed request"); continue; }
                    NsResponse resp;
                    memset(&resp, 0, sizeof resp);
                    handler(ctx, &req, &resp);
                    write_response(c, &resp);
                    nsb_free(&resp.body);
                }
                continue;
            }
            if (now - c->last > NS_HTTP_IDLE_SECS) conn_free(c);
        }
    }
    /* Flush any already-queued responses (e.g., from /api/quit) before closing. */
    double drain_end = ns_unix_time() + 1.0;
    while (ns_unix_time() < drain_end) {
        fd_set wr;
        FD_ZERO(&wr);
        sock_t maxfd = SOCK_BAD;
        bool pending = false;
        for (int i = 0; i < NS_HTTP_MAX_CONN; i++) {
            Conn *c = &conns[i];
            if (c->fd != SOCK_BAD && c->out.len > c->out_pos) {
                FD_SET(c->fd, &wr);
                if (maxfd == SOCK_BAD || c->fd > maxfd) maxfd = c->fd;
                pending = true;
            }
        }
        if (!pending) break;
        struct timeval tv = {0, 100000};
        int n = select((int)maxfd + 1, NULL, &wr, NULL, &tv);
        if (n <= 0) {
#ifndef _WIN32
            if (n < 0 && errno == EINTR) continue;
#endif
            if (n < 0) break;
            continue;
        }
        for (int i = 0; i < NS_HTTP_MAX_CONN; i++) {
            Conn *c = &conns[i];
            if (c->fd == SOCK_BAD || c->out.len <= c->out_pos || !FD_ISSET(c->fd, &wr)) continue;
            long w = (long)send(c->fd, c->out.data + c->out_pos, (int)NS_MIN(c->out.len - c->out_pos, (size_t)1 << 30), 0);
            if (w < 0 && !WOULD_BLOCK(sock_errno)) conn_free(c);
            else if (w > 0) c->out_pos += (size_t)w;
        }
    }
    for (int i = 0; i < NS_HTTP_MAX_CONN; i++) if (conns[i].fd != SOCK_BAD) conn_free(&conns[i]);
    sock_close(listener);
}
