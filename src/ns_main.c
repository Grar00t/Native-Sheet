/* Command line entry point: starts the local server and opens the browser,
 * or runs one of the batch subcommands. */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#else
#define WIN32_LEAN_AND_MEAN
#endif
#include "ns_app.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define NS_VERSION "1.0.0"

static volatile int g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

typedef struct {
    NsApp      *app;
    int         port;
    const char *ui_dir;
    double      last_recover;
    char        recover_path[1024];
} Server;

static void usage(FILE *f)
{
    fputs("Usage:\n"
          "  native-sheet [FILE] [--port N] [--host ADDR] [--no-browser] [--user NAME] [--ui-dir DIR]\n"
          "  native-sheet eval FORMULA          evaluate a formula and print the result\n"
          "  native-sheet convert IN OUT        convert between .xlsx, .csv and .tsv\n"
          "  native-sheet recalc IN [OUT]       recalculate a workbook and save it\n"
          "  native-sheet functions             list the worksheet functions\n"
          "  native-sheet --version\n"
          "\n"
          "The server listens on 127.0.0.1 only. The printed address contains an\n"
          "access token; requests without it are refused.\n",
          f);
}

static bool same_token(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    unsigned char d = la != lb;
    for (size_t i = 0; i < la && i < lb; i++) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0 && la == lb && la > 0;
}

/* Accepts only Host values that name this server, which blocks DNS
 * rebinding from other sites. */
static bool host_ok(const Server *sv, const char *host)
{
    char a[64], b[64], c[64];
    snprintf(a, sizeof a, "127.0.0.1:%d", sv->port);
    snprintf(b, sizeof b, "localhost:%d", sv->port);
    snprintf(c, sizeof c, "[::1]:%d", sv->port);
    if (!strcmp(host, a) || !ns_stricmp(host, b) || !strcmp(host, c)) return true;
    if (sv->port == 80) return !strcmp(host, "127.0.0.1") || !ns_stricmp(host, "localhost") || !strcmp(host, "[::1]");
    return false;
}

static bool origin_ok(const Server *sv, const char *origin)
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

/* Returns 1 if found and decoded cleanly, 0 if absent, -1 if malformed (e.g., %00 or overflow). */
static int query_param(const char *q, const char *key, char *out, size_t cap)
{
    size_t kl = strlen(key);
    for (const char *p = q; *p;) {
        const char *amp = strchr(p, '&');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        if (len > kl && p[kl] == '=' && !strncmp(p, key, kl)) {
            NsBuf tmp = {0};
            for (size_t i = kl + 1; i < len; i++) {
                char ch = p[i];
                if (ch == '+') ch = ' ';
                else if (ch == '%') {
                    if (i + 2 >= len || !isxdigit((unsigned char)p[i + 1]) || !isxdigit((unsigned char)p[i + 2])) {
                        nsb_free(&tmp);
                        return -1;
                    }
                    char hx[3] = {p[i + 1], p[i + 2], 0};
                    long v = strtol(hx, NULL, 16);
                    if (v == 0) { nsb_free(&tmp); return -1; }
                    ch = (char)v;
                    i += 2;
                }
                if (tmp.len + 1 >= cap) { nsb_free(&tmp); return -1; }
                nsb_putc(&tmp, ch);
            }
            if (cap) {
                if (tmp.len) memcpy(out, tmp.data, tmp.len);
                out[tmp.len] = 0;
            }
            nsb_free(&tmp);
            return 1;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static void serve_static(Server *sv, const char *path, NsResponse *r)
{
    if (path[0] != '/') { json_error(r, 404, "not found"); return; }
    if (!strcmp(path, "/")) path = "/index.html";
    /* Only plain relative names: letters, digits, '-', '_', '.', '/'. */
    for (const char *p = path; *p; p++) {
        char ch = *p;
        if (!(isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == '.' || ch == '/')) { json_error(r, 404, "not found"); return; }
    }
    if (strstr(path, "..") || strstr(path, "//")) { json_error(r, 404, "not found"); return; }
    if (sv->ui_dir) {
        char full[2048];
        int n = snprintf(full, sizeof full, "%s%s", sv->ui_dir, path);
        if (n < 0 || (size_t)n >= sizeof full) { json_error(r, 404, "not found"); return; }
#ifndef _WIN32
        char root_real[PATH_MAX], file_real[PATH_MAX];
        if (!realpath(sv->ui_dir, root_real) || !realpath(full, file_real)) { json_error(r, 404, "not found"); return; }
        size_t rlen = strlen(root_real);
        if (strncmp(file_real, root_real, rlen) != 0 ||
            (file_real[rlen] != '/' && !(rlen == 1 && root_real[0] == '/'))) {
            json_error(r, 404, "not found");
            return;
        }
        struct stat st;
        if (stat(file_real, &st) != 0 || !S_ISREG(st.st_mode)) { json_error(r, 404, "not found"); return; }
        const char *read_path = file_real;
#else
        const char *read_path = full;
#endif
        size_t len;
        char *data = ns_read_file(read_path, &len);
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

static void handle(void *ctx, const NsHttpRequest *req, NsResponse *r)
{
    Server *sv = ctx;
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
        int qp = query_param(req->query, "name", name, sizeof name);
        if (qp < 0) { json_error(r, 400, "invalid upload name"); return; }
        if (!name[0]) memcpy(name, "Book1.xlsx", 11);
        if (!ns_app_load_bytes(app, (const uint8_t *)req->body, req->body_len, name, err, sizeof err)) { json_error(r, 400, err); return; }
        r->status = 200;
        r->ctype = "application/json; charset=utf-8";
        nsb_puts(&r->body, "{\"ok\":true}");
        return;
    }
    if (!strcmp(cmd, "download")) {
        char fmt[16] = "xlsx", err[512];
        int qp = query_param(req->query, "format", fmt, sizeof fmt);
        if (qp < 0) { json_error(r, 400, "unsupported download format"); return; }
        if (qp == 1 && !fmt[0]) memcpy(fmt, "xlsx", 5);
        const char *ext;
        if (!strcmp(fmt, "xlsx")) ext = "xlsx";
        else if (!strcmp(fmt, "csv")) ext = "csv";
        else if (!strcmp(fmt, "tsv")) ext = "tsv";
        else { json_error(r, 400, "unsupported download format"); return; }
        NsBuf out = {0};
        if (ext[0] == 'c' || ext[0] == 't') {
            size_t len;
            char *csv = ns_csv_export(app->book, app->book->sheets[app->book->active], ext[0] == 'c' ? ',' : '\t', &len);
            nsb_put(&out, csv, len);
            free(csv);
            r->ctype = ext[0] == 'c' ? "text/csv; charset=utf-8" : "text/tab-separated-values; charset=utf-8";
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
        snprintf(r->disposition, sizeof r->disposition, "attachment; filename=\"%s.%s\"", k ? safe : "Book1", ext);
        r->body = out;
        r->status = 200;
        return;
    }
    if (!strcmp(cmd, "quit")) {
        g_stop = 1;
        r->status = 200;
        r->ctype = "application/json; charset=utf-8";
        nsb_puts(&r->body, "{\"ok\":true}");
        return;
    }
    ns_api_call(app, cmd, req->query, req->body, req->body_len, r);
}

static void recovery_path(Server *sv)
{
    const char *tmp = getenv("TMPDIR");
#ifdef _WIN32
    if (!tmp) tmp = getenv("TEMP");
#endif
    if (!tmp) tmp = "/tmp";
    unsigned char rnd[8];
    char hex[17];
    if (!ns_os_random_bytes(rnd, sizeof rnd))
        for (size_t i = 0; i < sizeof rnd; i++) rnd[i] = (unsigned char)ns_random_u64();
    ns_hex(rnd, sizeof rnd, hex);
    snprintf(sv->recover_path, sizeof sv->recover_path, "%s/native-sheet-recovered-%lld-%s.xlsx", tmp, (long long)ns_unix_time(), hex);
}

static bool write_recovery(Server *sv)
{
    NsApp *app = sv->app;
    if (!app->dirty) return false;
    NsBuf out = {0};
    char err[256];
    ns_recalc(app->book, true);
    bool ok = ns_xlsx_write(app->book, &out, err, sizeof err) &&
              ns_write_file_atomic_private(sv->recover_path, out.data, out.len);
    if (ok) sv->last_recover = ns_unix_time();
    nsb_free(&out);
    return ok;
}

static void on_idle(void *ctx)
{
    Server *sv = ctx;
    ns_app_tick(sv->app);
    /* Document recovery: a copy of unsaved work every five minutes. */
    if (sv->app->dirty && ns_unix_time() - sv->last_recover > 300 && ns_unix_time() - sv->app->last_change > 5) write_recovery(sv);
}

static void open_browser(const char *url)
{
#ifdef _WIN32
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#else
    pid_t pid = fork();
    if (pid == 0) {
#ifdef __APPLE__
        execlp("open", "open", url, (char *)NULL);
#else
        execlp("xdg-open", "xdg-open", url, (char *)NULL);
#endif
        _exit(127);
    }
    if (pid > 0) {
        /* Reap the launcher without blocking for long. */
        int st;
        for (int i = 0; i < 20; i++) {
            if (waitpid(pid, &st, WNOHANG) != 0) break;
            struct timespec ts = {0, 50000000};
            nanosleep(&ts, NULL);
        }
    }
#endif
}

static int cmd_eval(const char *formula)
{
    NsBook *b = ns_book_new();
    NsArena a = {0};
    bool ok;
    NsValue v = ns_eval_text(b, b->sheets[0], 0, 0, formula, &a, &ok);
    if (!ok) { fprintf(stderr, "error: the formula cannot be parsed\n"); ns_arena_free(&a); ns_book_free(b); return 1; }
    if (v.t == NV_ARR) {
        for (uint32_t r = 0; r < v.a->rows; r++) {
            for (uint32_t c = 0; c < v.a->cols; c++) {
                char *d = ns_value_display(b, NS_AT(v.a, r, c), 0, NULL);
                printf("%s%s", c ? "\t" : "", d);
                free(d);
            }
            printf("\n");
        }
    } else {
        char *d = ns_value_display(b, v, 0, NULL);
        printf("%s\n", d);
        free(d);
    }
    ns_arena_free(&a);
    ns_book_free(b);
    return v.t == NV_ERR ? 2 : 0;
}

static int cmd_convert(const char *in, const char *out, bool recalc_only)
{
    NsApp *app = ns_app_new();
    char err[512];
    if (!ns_app_open_file(app, in, err, sizeof err)) { fprintf(stderr, "error: %s\n", err); ns_app_free(app); return 1; }
    ns_mark_all_dirty(app->book);
    ns_recalc(app->book, true);
    const char *dst = out ? out : (recalc_only ? in : NULL);
    if (!dst) { fprintf(stderr, "error: no output file\n"); ns_app_free(app); return 1; }
    if (!ns_app_save(app, dst, err, sizeof err)) { fprintf(stderr, "error: %s\n", err); ns_app_free(app); return 1; }
    ns_app_free(app);
    return 0;
}

static int cmd_functions(void)
{
    for (size_t i = 0; i < ns_func_count(); i++) {
        const NsFunc *f = ns_func_at(i);
        printf("%-28s %-16s %s\n", f->name, ns_category_name(f->cat), f->args ? f->args : "");
    }
    return 0;
}

static bool parse_port(const char *s, int *out)
{
    if (!s || !*s) return false;
    for (const char *p = s; *p; p++) if (!isdigit((unsigned char)*p)) return false;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno == ERANGE || !end || *end != 0 || v < 0 || v > 65535) return false;
    *out = (int)v;
    return true;
}

int main(int argc, char **argv)
{
    ns_random_seed_os();
    if (argc >= 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) { usage(stdout); return 0; }
    if (argc >= 2 && !strcmp(argv[1], "--version")) { printf("Native Sheet %s\n", NS_VERSION); return 0; }
    if (argc >= 2 && !strcmp(argv[1], "eval")) {
        if (argc != 3) { usage(stderr); return 64; }
        return cmd_eval(argv[2]);
    }
    if (argc >= 2 && !strcmp(argv[1], "convert")) {
        if (argc != 4) { usage(stderr); return 64; }
        return cmd_convert(argv[2], argv[3], false);
    }
    if (argc >= 2 && !strcmp(argv[1], "recalc")) {
        if (argc != 3 && argc != 4) { usage(stderr); return 64; }
        return cmd_convert(argv[2], argc == 4 ? argv[3] : NULL, true);
    }
    if (argc >= 2 && !strcmp(argv[1], "functions")) return cmd_functions();

    const char *file = NULL, *host = "127.0.0.1", *ui_dir = NULL, *user = NULL;
    int port = 0;
    bool browser = true;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--port")) {
            if (i + 1 >= argc || !parse_port(argv[++i], &port)) { fprintf(stderr, "error: invalid port\n"); return 64; }
        } else if (!strcmp(argv[i], "--host")) {
            if (i + 1 >= argc) { fprintf(stderr, "error: --host requires an address\n"); return 64; }
            host = argv[++i];
        } else if (!strcmp(argv[i], "--ui-dir")) {
            if (i + 1 >= argc) { fprintf(stderr, "error: --ui-dir requires a directory\n"); return 64; }
            ui_dir = argv[++i];
        } else if (!strcmp(argv[i], "--user")) {
            if (i + 1 >= argc) { fprintf(stderr, "error: --user requires a name\n"); return 64; }
            user = argv[++i];
        } else if (!strcmp(argv[i], "--no-browser")) browser = false;
        else if (argv[i][0] == '-') { fprintf(stderr, "unknown option %s\n", argv[i]); usage(stderr); return 64; }
        else file = argv[i];
    }
    if (strcmp(host, "127.0.0.1") && strcmp(host, "::1")) {
        fprintf(stderr, "error: the server only listens on loopback addresses (127.0.0.1 or ::1)\n");
        return 64;
    }
    Server sv;
    memset(&sv, 0, sizeof sv);
    sv.app = ns_app_new();
    sv.ui_dir = ui_dir;
    if (user) snprintf(sv.app->user, sizeof sv.app->user, "%s", user);
    else {
        const char *u = getenv("USER");
#ifdef _WIN32
        if (!u) u = getenv("USERNAME");
#endif
        if (u && *u) snprintf(sv.app->user, sizeof sv.app->user, "%s", u);
    }
    if (file) {
        char err[512];
        if (!ns_app_open_file(sv.app, file, err, sizeof err)) {
            /* A path that does not exist yet becomes the save target. */
            FILE *probe = fopen(file, "rb");
            if (probe) { fclose(probe); fprintf(stderr, "error: %s\n", err); ns_app_free(sv.app); return 1; }
            free(sv.app->path);
            sv.app->path = ns_strdup(file);
        }
    }
    char err[256];
    int fd = ns_http_listen(host, port, &sv.port, err, sizeof err);
    if (fd < 0) { fprintf(stderr, "error: %s\n", err); ns_app_free(sv.app); return 1; }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    recovery_path(&sv);
    sv.last_recover = ns_unix_time();
    char url[256];
    snprintf(url, sizeof url, "http://%s:%d/#token=%s", strchr(host, ':') ? "[::1]" : host, sv.port, sv.app->token);
    printf("Native Sheet %s\n%s\nPress Ctrl+C to stop.\n", NS_VERSION, url);
    fflush(stdout);
    if (browser) open_browser(url);
    ns_http_serve(fd, handle, on_idle, &sv, &g_stop);
    if (sv.app->dirty && write_recovery(&sv)) {
        fprintf(stderr, "Unsaved changes were written to %s\n", sv.recover_path);
    }
    ns_app_free(sv.app);
    return 0;
}
