/* Command line entry point: starts the local server and opens the browser,
 * or runs one of the batch subcommands. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#else
#define WIN32_LEAN_AND_MEAN
#endif
#include "ns_app.h"

#include <ctype.h>
#include <signal.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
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
    NsServer sv;
    double   last_recover;
    char     recover_path[1024];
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

static void recovery_path(Server *sv)
{
    char *tmp = ns_getenv("TMPDIR");
#ifdef _WIN32
    if (!tmp) tmp = ns_getenv("TEMP");
#endif
    snprintf(sv->recover_path, sizeof sv->recover_path, "%s/native-sheet-recovered-%lld.xlsx", tmp ? tmp : "/tmp", (long long)ns_unix_time());
    free(tmp);
}

static void write_recovery(Server *sv)
{
    NsApp *app = sv->sv.app;
    if (!app->dirty) return;
    NsBuf out = {0};
    char err[256];
    ns_recalc(app->book, true);
    if (ns_xlsx_write(app->book, &out, err, sizeof err) && ns_write_file_private(sv->recover_path, out.data, out.len))
        sv->last_recover = ns_unix_time();
    nsb_free(&out);
}

static void on_idle(void *ctx)
{
    Server *sv = ctx;
    ns_app_tick(sv->sv.app);
    /* Document recovery: a copy of unsaved work every five minutes. */
    if (sv->sv.app->dirty && ns_unix_time() - sv->last_recover > 300 && ns_unix_time() - sv->sv.app->last_change > 5) write_recovery(sv);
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
    if (!ok) { fprintf(stderr, "error: the formula cannot be parsed\n"); ns_book_free(b); return 1; }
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

int main(int argc, char **argv)
{
#ifdef _WIN32
    /* Arguments arrive in the legacy code page; take the UTF-16 command line
     * instead so file names in any language work, and print UTF-8. */
    int wargc = 0;
    wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv) {
        char **u = ns_alloc(sizeof(char *) * ((size_t)wargc + 1));
        for (int i = 0; i < wargc; i++) u[i] = ns_from_wide(wargv[i]);
        LocalFree(wargv);
        argc = wargc;
        argv = u;
    }
    SetConsoleOutputCP(CP_UTF8);
#endif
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
        if (!strcmp(argv[i], "--port") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--host") && i + 1 < argc) host = argv[++i];
        else if (!strcmp(argv[i], "--ui-dir") && i + 1 < argc) ui_dir = argv[++i];
        else if (!strcmp(argv[i], "--user") && i + 1 < argc) user = argv[++i];
        else if (!strcmp(argv[i], "--no-browser")) browser = false;
        else if (argv[i][0] == '-') { fprintf(stderr, "unknown option %s\n", argv[i]); usage(stderr); return 64; }
        else file = argv[i];
    }
    if (strcmp(host, "127.0.0.1") && strcmp(host, "::1")) {
        fprintf(stderr, "error: the server only listens on loopback addresses (127.0.0.1 or ::1)\n");
        return 64;
    }
    if (port < 0 || port > 65535) { fprintf(stderr, "error: invalid port\n"); return 64; }
    Server sv;
    memset(&sv, 0, sizeof sv);
    sv.sv.app = ns_app_new();
    if (!sv.sv.app->token[0]) {
        fprintf(stderr, "error: the operating system's random number generator is unavailable, so no access token can be created\n");
        ns_app_free(sv.sv.app);
        return 1;
    }
    sv.sv.ui_dir = ui_dir;
    sv.sv.stop = &g_stop;
    if (user) snprintf(sv.sv.app->user, sizeof sv.sv.app->user, "%s", user);
    else {
        char *u = ns_getenv("USER");
#ifdef _WIN32
        if (!u) u = ns_getenv("USERNAME");
#endif
        if (u && *u) snprintf(sv.sv.app->user, sizeof sv.sv.app->user, "%s", u);
        free(u);
    }
    if (file) {
        char err[512];
        if (!ns_app_open_file(sv.sv.app, file, err, sizeof err)) {
            /* A path that does not exist yet becomes the save target. */
            FILE *probe = ns_fopen(file, "rb");
            if (probe) { fclose(probe); fprintf(stderr, "error: %s\n", err); ns_app_free(sv.sv.app); return 1; }
            free(sv.sv.app->path);
            sv.sv.app->path = ns_strdup(file);
        }
    }
    char err[256];
    int fd = ns_http_listen(host, port, &sv.sv.port, err, sizeof err);
    if (fd < 0) { fprintf(stderr, "error: %s\n", err); ns_app_free(sv.sv.app); return 1; }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    recovery_path(&sv);
    sv.last_recover = ns_unix_time();
    char url[256];
    snprintf(url, sizeof url, "http://%s:%d/#token=%s", strchr(host, ':') ? "[::1]" : host, sv.sv.port, sv.sv.app->token);
    printf("Native Sheet %s\n%s\nPress Ctrl+C to stop.\n", NS_VERSION, url);
    fflush(stdout);
    if (browser) open_browser(url);
    /* The handler takes the NsServer, which is the first member of Server. */
    ns_http_serve(fd, ns_server_handle, on_idle, &sv, &g_stop);
    if (sv.sv.app->dirty) {
        write_recovery(&sv);
        if (sv.last_recover > 0) fprintf(stderr, "Unsaved changes were written to %s\n", sv.recover_path);
    }
    ns_app_free(sv.sv.app);
    return 0;
}
