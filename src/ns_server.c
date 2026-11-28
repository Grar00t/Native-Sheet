/* Request handling for the local server: security checks (Host, Origin,
 * token), static UI files and the /api/ endpoints. Separate from main so
 * the policy can be tested without sockets. */
#include "ns_app.h"

#include <ctype.h>

static bool same_token(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    unsigned char d = la != lb;
    for (size_t i = 0; i < la && i < lb; i++) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0 && la == lb && la > 0;
}

/* Accepts only Host values that name this server, which blocks DNS
 * rebinding from other sites. */
static bool host_ok(const NsServer *sv, const char *host)
{
    char a[64], b[64], c[64];
    snprintf(a, sizeof a, "127.0.0.1:%d", sv->port);
    snprintf(b, sizeof b, "localhost:%d", sv->port);
    snprintf(c, sizeof c, "[::1]:%d", sv->port);
    return !strcmp(host, a) || !ns_stricmp(host, b) || !strcmp(host, c);
}

static bool origin_ok(const NsServer *sv, const char *origin)
{
    if (!*origin) return true;
    char a[80], b[80], c[80];
    snprintf(a, sizeof a, "http://127.0.0.1:%d", sv->port);
    snprintf(b, sizeof b, "http://localhost:%d", sv->port);
    snprintf(c, sizeof c, "http://[::1]:%d", sv->port);
    return !strcmp(origin, a) || !ns_stricmp(origin, b) || !strcmp(origin, c);
}

static const char *mime_for(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcmp(dot, ".html")) return "text/html; charset=utf-8";
    if (!strcmp(dot, ".js")) return "text/javascript; charset=utf-8";
    if (!strcmp(dot, ".css")) return "text/css; charset=utf-8";
    if (!strcmp(dot, ".svg")) return "image/svg+xml";
    if (!strcmp(dot, ".png")) return "image/png";
    if (!strcmp(dot, ".json")) return "application/json";
    if (!strcmp(dot, ".woff2")) return "font/woff2";
    return "application/octet-stream";
}

static void json_error(NsResponse *r, int status, const char *msg)
{
    r->status = status;
    r->ctype = "application/json; charset=utf-8";
    nsb_clear(&r->body);
    nsb_puts(&r->body, "{\"ok\":false,\"error\":");
    nj_write_cstr(&r->body, msg);
    nsb_putc(&r->body, '}');
}

static bool query_param(const char *q, const char *key, char *out, size_t cap)
{
    size_t kl = strlen(key);
    for (const char *p = q; *p;) {
        const char *amp = strchr(p, '&');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        if (len > kl && p[kl] == '=' && !strncmp(p, key, kl)) {
            size_t o = 0;
            for (size_t i = kl + 1; i < len && o + 1 < cap; i++) {
                char ch = p[i];
                if (ch == '+') ch = ' ';
                else if (ch == '%' && i + 2 < len) {
                    char hx[3] = {p[i + 1], p[i + 2], 0};
                    ch = (char)strtol(hx, NULL, 16);
                    i += 2;
                }
                out[o++] = ch;
            }
            out[o] = 0;
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static void serve_static(NsServer *sv, const char *path, NsResponse *r)
{
    if (!strcmp(path, "/")) path = "/index.html";
    /* Only plain relative names: letters, digits, '-', '_', '.', '/'. */
    for (const char *p = path; *p; p++) {
        char ch = *p;
        if (!(isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == '.' || ch == '/')) { json_error(r, 404, "not found"); return; }
    }
    if (strstr(path, "..") || strstr(path, "//")) { json_error(r, 404, "not found"); return; }
    if (sv->ui_dir) {
        char full[2048];
        snprintf(full, sizeof full, "%s%s", sv->ui_dir, path);
        size_t len;
        char *data = ns_read_file(full, &len);
        if (!data) { json_error(r, 404, "not found"); return; }
        nsb_put(&r->body, data, len);
        free(data);
        r->status = 200;
        r->ctype = mime_for(path);
        return;
    }
    const NsAsset *a = ns_asset_find(path + 1);
    if (!a) { json_error(r, 404, "not found"); return; }
    nsb_put(&r->body, a->data, a->len);
    r->status = 200;
    r->ctype = a->mime;
}

void ns_server_handle(void *ctx, const NsHttpRequest *req, NsResponse *r)
{
    NsServer *sv = ctx;
    NsApp *app = sv->app;
    if (!host_ok(sv, req->host)) { json_error(r, 421, "unexpected Host header"); return; }
    if (strncmp(req->path, "/api/", 5) != 0) {
        if (strcmp(req->method, "GET") && strcmp(req->method, "HEAD")) { json_error(r, 405, "method not allowed"); return; }
        serve_static(sv, req->path, r);
        if (!strcmp(req->method, "HEAD")) nsb_clear(&r->body);
        return;
    }
    if (!origin_ok(sv, req->origin)) { json_error(r, 403, "cross-origin requests are not allowed"); return; }
    if (!same_token(req->token, app->token)) { json_error(r, 401, "missing or wrong access token; open the address printed when the server started"); return; }
    if (strcmp(req->method, "POST")) { json_error(r, 405, "use POST"); return; }
    const char *cmd = req->path + 5;
    if (!strcmp(cmd, "upload")) {
        char name[512] = "Book1.xlsx", err[512];
        query_param(req->query, "name", name, sizeof name);
        if (!ns_app_load_bytes(app, (const uint8_t *)req->body, req->body_len, name, err, sizeof err)) { json_error(r, 400, err); return; }
        r->status = 200;
        r->ctype = "application/json; charset=utf-8";
        nsb_puts(&r->body, "{\"ok\":true}");
        return;
    }
    if (!strcmp(cmd, "download")) {
        char fmt[16] = "xlsx", err[512];
        query_param(req->query, "format", fmt, sizeof fmt);
        NsBuf out = {0};
        if (!strcmp(fmt, "csv") || !strcmp(fmt, "tsv")) {
            size_t len;
            char *csv = ns_csv_export(app->book, app->book->sheets[app->book->active], fmt[0] == 'c' ? ',' : '\t', &len);
            nsb_put(&out, csv, len);
            free(csv);
            r->ctype = fmt[0] == 'c' ? "text/csv; charset=utf-8" : "text/tab-separated-values; charset=utf-8";
        } else {
            ns_recalc(app->book, true);
            if (!ns_xlsx_write(app->book, &out, err, sizeof err)) { nsb_free(&out); json_error(r, 500, err); return; }
            r->ctype = "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";
        }
        /* The file name is ASCII-filtered for the header. */
        char safe[200];
        size_t k = 0;
        for (const char *p = app->title; *p && k + 1 < sizeof safe; p++)
            safe[k++] = (isalnum((unsigned char)*p) || *p == '-' || *p == '_' || *p == ' ' || *p == '.') ? *p : '_';
        safe[k] = 0;
        snprintf(r->disposition, sizeof r->disposition, "attachment; filename=\"%s.%s\"", k ? safe : "Book1", fmt);
        r->body = out;
        r->status = 200;
        return;
    }
    if (!strcmp(cmd, "quit")) {
        if (sv->stop) *sv->stop = 1;
        r->status = 200;
        r->ctype = "application/json; charset=utf-8";
        nsb_puts(&r->body, "{\"ok\":true}");
        return;
    }
    ns_api_call(app, cmd, req->query, req->body, req->body_len, r);
}

