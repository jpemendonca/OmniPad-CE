#include "update.h"
#include "https.h"
#include "json.h"
#include "log.h"
#include "sha256.h"
#include "ui_text.h"
#include "util.h"
#include "version.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define RELEASE_API   "https://api.github.com/repos/jpemendonca/OmniPad-CE/releases/latest"
#define ASSET_NAME    "OmniPad-CE.elf"
#define ELFLDR_PORT   9021
#define ANSWER_MAX    (512 * 1024)
#define URL_MAX       2048
#define ELF_MIN       (100 * 1024)
#define ELF_MAX       (16 * 1024 * 1024)
#define FIRST_CHECK_S 10
#define CHECK_EVERY_S (6 * 3600)

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_thread;
static int g_started, g_stop, g_install_now;
static int (*g_busy)(void);
static char g_dir[256];
static char g_latest[64], g_url[URL_MAX], g_sha[65], g_state[16] = "idle", g_error[192];
static long long g_loaded, g_total = -1;

static const char *skip_v(const char *s)
{
    return (s[0] == 'v' || s[0] == 'V') ? s + 1 : s;
}

int upd_version_cmp(const char *a, const char *b)
{
    a = skip_v(a);
    b = skip_v(b);
    for (int i = 0; i < 3; i++) {
        char *ea, *eb;
        long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
        if (x != y) return x < y ? -1 : 1;
        a = *ea == '.' ? ea + 1 : ea;
        b = *eb == '.' ? eb + 1 : eb;
    }
    return 0;
}

int upd_parse_release(const char *json, char *tag, size_t tn, char *url, size_t un, char *sha, size_t sn,
                      char *err, size_t errn)
{
    char name[128], digest[96];
    const char *p, *item;
    if (!json_str(json, "tag_name", tag, tn) || !tag[0]) {
        snprintf(err, errn, "the answer has no release");
        return 0;
    }
    for (p = json_get(json, "assets"); p && (p = json_next(p, &item)) != NULL;) {
        if (!json_str(item, "name", name, sizeof(name)) || strcmp(name, ASSET_NAME) != 0) continue;
        if (!json_str(item, "browser_download_url", url, un) || strncmp(url, "https://", 8) != 0) break;
        if (!json_str(item, "digest", digest, sizeof(digest)) || strncmp(digest, "sha256:", 7) != 0 ||
            strlen(digest + 7) != 64 || sn < 65) {
            snprintf(err, errn, "the release gives no SHA-256 for %s", ASSET_NAME);
            return 0;
        }
        for (int i = 0; i < 64; i++) sha[i] = (char)tolower((unsigned char)digest[7 + i]);
        sha[64] = 0;
        return 1;
    }
    snprintf(err, errn, "the release has no %s", ASSET_NAME);
    return 0;
}

int upd_file_ok(const char *path, const char *sha, char *err, size_t errn)
{
    static unsigned char buf[16384];
    static const char digits[] = "0123456789abcdef";
    unsigned char sum[32];
    char got[65];
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < ELF_MIN || st.st_size > ELF_MAX) {
        snprintf(err, errn, "the file has the wrong size");
        return 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, errn, "the file cannot be read");
        return 0;
    }
    sha256_t h;
    sha256_init(&h);
    size_t n, total = 0;
    int elf = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (!total) elf = n >= 4 && !memcmp(buf, "\x7f" "ELF", 4);
        sha256_update(&h, buf, n);
        total += n;
    }
    fclose(f);
    sha256_final(&h, sum);
    for (int i = 0; i < 32; i++) {
        got[2 * i] = digits[sum[i] >> 4];
        got[2 * i + 1] = digits[sum[i] & 15];
    }
    got[64] = 0;
    if (!elf) {
        snprintf(err, errn, "the file is not an ELF");
        return 0;
    }
    if (strcmp(got, sha) != 0) {
        snprintf(err, errn, "the file's SHA-256 does not match the release");
        return 0;
    }
    return 1;
}

static void set_state(const char *state, const char *error)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_state, sizeof(g_state), "%s", state);
    snprintf(g_error, sizeof(g_error), "%s", error ? error : "");
    pthread_mutex_unlock(&g_lock);
}

static int newer_locked(void)
{
    return g_latest[0] && upd_version_cmp(g_latest, ANYPAD_VERSION) > 0;
}

/* s as the body of a JSON string */
static void escape(char *out, size_t cap, const char *s)
{
    size_t o = 0;
    for (; *s && o + 7 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c < 0x20) o += (size_t)snprintf(out + o, cap - o, "\\u%04x", c);
        else out[o++] = (char)c;
    }
    out[o] = 0;
}

int upd_json(char *out, size_t n)
{
    char latest[140], error[400];
    pthread_mutex_lock(&g_lock);
    escape(latest, sizeof(latest), g_latest);
    escape(error, sizeof(error), g_error);
    int k = snprintf(out, n, "\"update\":{\"current\":\"%s\",\"latest\":\"%s\",\"available\":%s,\"state\":\"%s\","
                     "\"error\":\"%s\",\"loaded\":%lld,\"total\":%lld}",
                     ANYPAD_VERSION, latest, newer_locked() ? "true" : "false", g_state, error, g_loaded, g_total);
    pthread_mutex_unlock(&g_lock);
    return k < 0 ? 0 : k;
}

static void check(void)
{
    static char url[URL_MAX];
    char *answer = malloc(ANSWER_MAX), err[192] = "", tag[64], sha[65];
    if (!answer) return;
    set_state("checking", NULL);
    long long length;
    size_t got = 0;
    https_conn_t *c = https_open(RELEASE_API, 0, &length, err, sizeof(err));
    if (c) {
        int r;
        while (got + 1 < ANSWER_MAX && (r = https_read(c, answer + got, ANSWER_MAX - 1 - got)) > 0) got += (size_t)r;
        https_close(c);
    }
    answer[got] = 0;
    if (!c) {
        log_line("update: GitHub did not answer (%s)", err);
        set_state("idle", NULL);
    } else if (!upd_parse_release(answer, tag, sizeof(tag), url, sizeof(url), sha, sizeof(sha), err, sizeof(err))) {
        log_line("update: %s", err);
        set_state("idle", NULL);
    } else {
        pthread_mutex_lock(&g_lock);
        int changed = strcmp(g_latest, skip_v(tag)) != 0;
        snprintf(g_latest, sizeof(g_latest), "%s", skip_v(tag));
        snprintf(g_url, sizeof(g_url), "%s", url);
        snprintf(g_sha, sizeof(g_sha), "%s", sha);
        int newer = newer_locked();
        snprintf(g_state, sizeof(g_state), "idle");
        g_error[0] = 0;
        pthread_mutex_unlock(&g_lock);
        if (changed)
            log_line("update: latest release %s, this is %s%s", skip_v(tag), ANYPAD_VERSION, newer ? ": newer one found" : "");
    }
    free(answer);
}

/* Sends the ELF to the loader's elfldr, which starts it; the new copy then stops this one with the
 * stop flag, as when the user sends it by hand */
static int launch(const char *path, char *err, size_t errn)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(ELFLDR_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        snprintf(err, errn, "no loader answers on port %d (%s)", ELFLDR_PORT, strerror(errno));
        if (s >= 0) close(s);
        return 0;
    }
    static char buf[16384];
    FILE *f = fopen(path, "rb");
    size_t n;
    int ok = f != NULL;
    while (ok && (n = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (size_t off = 0; ok && off < n;) {
            ssize_t w = send(s, buf + off, n - off, 0);
            if (w <= 0) ok = 0;
            else off += (size_t)w;
        }
    }
    if (f) fclose(f);
    close(s);
    if (!ok) snprintf(err, errn, "the loader did not take the file");
    return ok;
}

static void install(void)
{
    static char url[URL_MAX], buf[16384];
    char sha[65], version[64], part[320], elf[320], err[192] = "", where[300];
    pthread_mutex_lock(&g_lock);
    snprintf(url, sizeof(url), "%s", g_url);
    snprintf(sha, sizeof(sha), "%s", g_sha);
    snprintf(version, sizeof(version), "%s", g_latest);
    g_loaded = 0;
    g_total = -1;
    snprintf(g_state, sizeof(g_state), "downloading");
    g_error[0] = 0;
    pthread_mutex_unlock(&g_lock);
    mkdir(g_dir, 0755);
    snprintf(part, sizeof(part), "%s/%s.part", g_dir, ASSET_NAME);
    snprintf(elf, sizeof(elf), "%s/%s", g_dir, ASSET_NAME);
    https_url_for_log(url, where, sizeof(where));
    log_line("update: downloading %s from %s", version, where);

    /* The file's certificate is not checked: the PS5 does not verify with the embedded roots, and its own
     * list failed release-assets.githubusercontent.com, where GitHub sends the file (PS5 Download Manager,
     * 10 Dec). The SHA-256 it must match came from api.github.com, which is checked, so a changed file is
     * still refused (maintainer, 10 Dec). */
    long long length;
    https_conn_t *c = https_open(url, 1, &length, err, sizeof(err));
    FILE *f = c ? fopen(part, "wb") : NULL;
    int ok = f != NULL;
    if (c && !f) snprintf(err, sizeof(err), "cannot write %s", part);
    if (c) {
        pthread_mutex_lock(&g_lock);
        g_total = length;
        pthread_mutex_unlock(&g_lock);
    }
    int n = 0;
    long long got = 0;
    while (ok && (n = https_read(c, buf, sizeof(buf))) > 0) {
        got += n;
        if (got > ELF_MAX || fwrite(buf, 1, (size_t)n, f) != (size_t)n) ok = 0;
        pthread_mutex_lock(&g_lock);
        g_loaded = got;
        pthread_mutex_unlock(&g_lock);
    }
    if (ok && n < 0) ok = 0;
    if (f && fclose(f) != 0) ok = 0;
    if (c) https_close(c);
    if (c && f && !ok && !err[0]) snprintf(err, sizeof(err), "the download stopped");
    if (ok && (!upd_file_ok(part, sha, err, sizeof(err)) || rename(part, elf) != 0)) {
        if (!err[0]) snprintf(err, sizeof(err), "cannot keep the file");
        ok = 0;
    }
    if (!ok) {
        unlink(part);
        log_line("update: %s not installed: %s", version, err);
        set_state("error", err);
        return;
    }
    /* A controller connected during the download would drop when the new copy takes over */
    if (g_busy && g_busy()) {
        log_line("update: %s checked, but a controller connected meanwhile; not started", version);
        set_state("error", "busy");
        return;
    }

    log_line("update: %s checked (SHA-256 matches), starting it", version);
    set_state("launching", NULL);
    notify_ps5(ui_text(UI_UPDATING), version);
    if (!launch(elf, err, sizeof(err))) {
        log_line("update: %s; it waits in %s", err, elf);
        set_state("manual", err);
        notify_ps5(ui_text(UI_UPDATE_MANUAL), version);
    }
    /* On success the new copy stops this one within a second */
}

/* Only the user starts an update, from the dashboard (maintainer, 10 Dec) */
static void *loop(void *arg)
{
    (void)arg;
    long next_check = now_ms() + FIRST_CHECK_S * 1000L;
    while (!__atomic_load_n(&g_stop, __ATOMIC_RELAXED)) {
        sleep_ms(1000);
        long now = now_ms();
        if (now >= next_check) {
            next_check = now + CHECK_EVERY_S * 1000L;
            check();
        }
        if (__atomic_exchange_n(&g_install_now, 0, __ATOMIC_RELAXED)) install();
    }
    return NULL;
}

void upd_init(const char *state_dir, int (*busy)(void))
{
    g_busy = busy;
    snprintf(g_dir, sizeof(g_dir), "%s/update", state_dir);
#ifdef __PROSPERO__
    if (pthread_create(&g_thread, NULL, loop, NULL) == 0) g_started = 1;
    else log_line("update: the update thread did not start");
#else
    /* The PC build has no HTTPS: GitHub is not asked */
    (void)loop;
#endif
}

void upd_stop(void)
{
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELAXED);
    if (g_started) pthread_join(g_thread, NULL);
    g_started = 0;
}

int upd_start(char *err, size_t errn)
{
    pthread_mutex_lock(&g_lock);
    int newer = newer_locked(), running = !strcmp(g_state, "downloading") || !strcmp(g_state, "launching");
    pthread_mutex_unlock(&g_lock);
    if (!g_started) {
        snprintf(err, errn, "updates work on the PS5 only");
        return 0;
    }
    if (!newer || running) {
        snprintf(err, errn, running ? "an update is already running" : "this is the newest version");
        return 0;
    }
    if (g_busy && g_busy()) {
        snprintf(err, errn, "busy");
        log_line("update: refused, a controller is connected");
        return 0;
    }
    __atomic_store_n(&g_install_now, 1, __ATOMIC_RELAXED);
    return 1;
}
