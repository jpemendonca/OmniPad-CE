#include "https.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define URL_MAX   4096
#define MAX_HOPS  5

void https_url_for_log(const char *url, char *out, size_t n)
{
    size_t k = strcspn(url, "?#");
    if (n) snprintf(out, n, "%.*s%s", (int)k, url, url[k] ? " (+query)" : "");
}

int https_header(const char *headers, size_t len, const char *name, char *out, size_t n)
{
    size_t nlen = strlen(name), i = 0;
    if (n == 0) return 0;
    out[0] = 0;
    while (i < len) {
        size_t end = i;
        while (end < len && headers[end] != '\n') end++;
        if (end - i > nlen && strncasecmp(headers + i, name, nlen) == 0 && headers[i + nlen] == ':') {
            size_t v = i + nlen + 1, e = end;
            while (v < e && (headers[v] == ' ' || headers[v] == '\t')) v++;
            while (e > v && (headers[e - 1] == '\r' || headers[e - 1] == ' ' || headers[e - 1] == '\t')) e--;
            size_t k = e - v < n - 1 ? e - v : n - 1;
            memcpy(out, headers + v, k);
            out[k] = 0;
            return 1;
        }
        i = end + 1;
    }
    return 0;
}

#ifdef __PROSPERO__

#include <pthread.h>
#include <stdint.h>

#include "certs_pem.h"  /* generated from assets/certs/mozilla-roots.pem by tools/embed_web.py */

int sceNetInit(void);
int sceNetPoolCreate(const char *name, int size, int flags);
int sceSslInit(size_t pool_size);
int sceHttpInit(int net_pool, int ssl_ctx, size_t pool_size);
int sceHttpCreateTemplate(int http_ctx, const char *user_agent, int http_ver, int auto_proxy);
int sceHttpDeleteTemplate(int tmpl);
int sceHttpCreateConnectionWithURL(int tmpl, const char *url, int keepalive);
int sceHttpDeleteConnection(int conn);
int sceHttpCreateRequestWithURL2(int conn, const char *method, const char *url, uint64_t content_length);
int sceHttpDeleteRequest(int req);
int sceHttpSendRequest(int req, const void *data, size_t size);
int sceHttpGetStatusCode(int req, int *status);
int sceHttpGetAllResponseHeaders(int req, char **headers, size_t *size);
int sceHttpReadData(int req, void *data, size_t size);
int sceHttpSetAutoRedirect(int id, int enable);
int sceHttpSetConnectTimeOut(int id, uint32_t usec);
int sceHttpSetRecvTimeOut(int id, uint32_t usec);
int sceHttpSetSendTimeOut(int id, uint32_t usec);
int sceHttpSetResolveTimeOut(int id, uint32_t usec);
int sceHttpSetResponseHeaderMaxSize(int id, size_t size);
int sceHttpsGetSslError(int req, int *err, uint32_t *detail);
typedef int (*https_cb_t)(int ssl_ctx, unsigned int verify_err, void *const certs[], int cert_num, void *arg);
int sceHttpsSetSslCallback(int id, https_cb_t cb, void *arg);
typedef struct {
    const char *ptr;
    size_t size;
} ssl_data_t;
int sceHttpsLoadCert(int http_ctx, int ca_num, const ssl_data_t **ca_list, const ssl_data_t *cert,
                     const ssl_data_t *key);
/* Three size_t and an int in the PS4 SDK; padded in case the PS5 struct grew */
typedef struct {
    size_t pool_size, max_inuse, cur_inuse;
    int32_t reserved;
    char pad[64];
} pool_stats_t;
int sceHttpGetMemoryPoolStats(int http_ctx, pool_stats_t *st);
int sceSslGetMemoryPoolStats(int ssl_ctx, pool_stats_t *st);

/* Never sceHttpsDisableOption: on the console it does not return and takes the process with it
 * (PS5 Download Manager, PS5 13.60, 1 Dec). Skipping verification is an SSL callback that accepts. */

#define HTTP_VER_1_1  2
#define USER_AGENT    "OmniPad-CE"
/* GitHub's answers were "header too large" (0x80431073) with the default (PS5 Download Manager, 1 Dec) */
#define HDR_MAX       (64 * 1024)
/* One request at a time. PS5 Download Manager saw about 75 KB of SSL pool per connection (1 Dec). */
#define NET_POOL      (128 * 1024)
#define SSL_POOL      (2 * 1024 * 1024)
#define HTTP_POOL     (2 * 1024 * 1024)

struct https_conn {
    int tmpl, conn, req;
    int status;
    const char *hdrs;
    size_t hdr_len;
};

static pthread_mutex_t g_init_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_ready, g_tried;
static int g_http_ctx = -1, g_ssl_ctx = -1;

static int accept_any(int ssl_ctx, unsigned int verify_err, void *const certs[], int cert_num, void *arg)
{
    (void)ssl_ctx;
    (void)verify_err;
    (void)certs;
    (void)cert_num;
    (void)arg;
    return 0;
}

/* The payload sees no certificate store of the console, and every host failed as "unknown CA"
 * until the embedded roots were loaded as PEM (PS5 Download Manager, PS5 13.60, 1-10 Dec). */
static int load_roots(void)
{
    static const char begin[] = "-----BEGIN CERTIFICATE-----", end_mark[] = "-----END CERTIFICATE-----";
    int count = 0;
    for (const char *q = CERTS_PEM; (q = strstr(q, begin)) != NULL; q++) count++;
    ssl_data_t *items = calloc((size_t)count, sizeof(*items));
    const ssl_data_t **ptrs = calloc((size_t)count, sizeof(*ptrs));
    char *pool = malloc(CERTS_PEM_LEN + (size_t)count * 2 + 1);
    int n = 0, loaded = 0;
    if (items && ptrs && pool) {
        char *o = pool;
        for (const char *p = CERTS_PEM, *b; (b = strstr(p, begin)) != NULL && n < count;) {
            const char *e = strstr(b, end_mark);
            if (!e) break;
            e += sizeof(end_mark) - 1;
            items[n].ptr = o;
            memcpy(o, b, (size_t)(e - b));
            o += e - b;
            *o++ = '\n';
            items[n].size = (size_t)(o - items[n].ptr);
            *o++ = 0;
            ptrs[n] = &items[n];
            n++;
            p = e;
        }
        int r = sceHttpsLoadCert(g_http_ctx, n, ptrs, NULL, NULL);
        if (r == 0) {
            loaded = n;
        } else {
            for (int i = 0; i < n; i++)
                if (sceHttpsLoadCert(g_http_ctx, 1, &ptrs[i], NULL, NULL) == 0) loaded++;
            log_line("https: loading %d roots in one call failed (0x%08x), one by one: %d", n, (unsigned)r, loaded);
        }
    }
    free(items);
    free(ptrs);
    free(pool);
    log_line("https: %d of %d root certificates loaded", loaded, count);
    return loaded;
}

int https_init(void)
{
    pthread_mutex_lock(&g_init_lock);
    if (!g_tried) {
        g_tried = 1;
        int r = sceNetInit();
        if (r < 0) log_line("https: sceNetInit 0x%08x", (unsigned)r);
        int net = sceNetPoolCreate("omnipad", NET_POOL, 0);
        if (net < 0) log_line("https: sceNetPoolCreate failed (0x%08x)", (unsigned)net);
        else if ((g_ssl_ctx = sceSslInit(SSL_POOL)) < 0) log_line("https: sceSslInit failed (0x%08x)", (unsigned)g_ssl_ctx);
        else if ((g_http_ctx = sceHttpInit(net, g_ssl_ctx, HTTP_POOL)) < 0) log_line("https: sceHttpInit failed (0x%08x)", (unsigned)g_http_ctx);
        else g_ready = load_roots() > 0;
    }
    int ready = g_ready;
    pthread_mutex_unlock(&g_init_lock);
    return ready;
}

static void log_pools(void)
{
    static int said;
    if (said) return;
    said = 1;
    pool_stats_t h, s;
    memset(&h, 0, sizeof(h));
    memset(&s, 0, sizeof(s));
    sceHttpGetMemoryPoolStats(g_http_ctx, &h);
    sceSslGetMemoryPoolStats(g_ssl_ctx, &s);
    log_line("https: pools used at most: http %zu of %zu KB, ssl %zu of %zu KB", h.max_inuse / 1024, h.pool_size / 1024,
             s.max_inuse / 1024, s.pool_size / 1024);
}

static void conn_free(https_conn_t *c)
{
    if (c->req >= 0) sceHttpDeleteRequest(c->req);
    if (c->conn >= 0) sceHttpDeleteConnection(c->conn);
    if (c->tmpl >= 0) sceHttpDeleteTemplate(c->tmpl);
    free(c);
}

static void url_host(const char *url, char *out, size_t n)
{
    const char *s = strstr(url, "://");
    s = s ? s + 3 : url;
    snprintf(out, n, "%.*s", (int)strcspn(s, "/?#"), s);
}

/* One request, no redirects. NULL when there was no answer (err says why). */
static https_conn_t *open_once(const char *url, int insecure, char *err, size_t errn)
{
    char host[256];
    url_host(url, host, sizeof(host));
    https_conn_t *c = calloc(1, sizeof(*c));
    if (!c) {
        snprintf(err, errn, "out of memory");
        return NULL;
    }
    c->conn = c->req = -1;
    c->tmpl = sceHttpCreateTemplate(g_http_ctx, USER_AGENT, HTTP_VER_1_1, 0);
    if (c->tmpl < 0) {
        snprintf(err, errn, "the HTTP library refused a new request (0x%08x)", (unsigned)c->tmpl);
        free(c);
        return NULL;
    }
    sceHttpSetResolveTimeOut(c->tmpl, 15 * 1000000);
    sceHttpSetConnectTimeOut(c->tmpl, 20 * 1000000);
    sceHttpSetSendTimeOut(c->tmpl, 20 * 1000000);
    sceHttpSetRecvTimeOut(c->tmpl, 30 * 1000000);
    sceHttpSetAutoRedirect(c->tmpl, 0);
    sceHttpSetResponseHeaderMaxSize(c->tmpl, HDR_MAX);
    if (insecure) sceHttpsSetSslCallback(c->tmpl, accept_any, NULL);
    c->conn = sceHttpCreateConnectionWithURL(c->tmpl, url, 1);
    if (c->conn < 0) {
        snprintf(err, errn, "bad URL or no connection slot (0x%08x)", (unsigned)c->conn);
        conn_free(c);
        return NULL;
    }
    c->req = sceHttpCreateRequestWithURL2(c->conn, "GET", url, 0);
    if (c->req < 0) {
        snprintf(err, errn, "the HTTP library refused the request (0x%08x)", (unsigned)c->req);
        conn_free(c);
        return NULL;
    }
    int r = sceHttpSendRequest(c->req, NULL, 0);
    if (r < 0) {
        int ssl_err = 0;
        uint32_t detail = 0;
        if (sceHttpsGetSslError(c->req, &ssl_err, &detail) == 0 && (ssl_err || detail))
            snprintf(err, errn, "%s: %s (ssl 0x%08x, detail 0x%x)", host,
                     (detail & 0x3E) ? "certificate not trusted" : "secure connection failed", (unsigned)ssl_err, (unsigned)detail);
        else
            snprintf(err, errn, "%s: no answer (0x%08x)", host, (unsigned)r);
        conn_free(c);
        return NULL;
    }
    log_pools();
    r = sceHttpGetStatusCode(c->req, &c->status);
    if (r < 0) {
        snprintf(err, errn, "%s: bad answer (0x%08x)", host, (unsigned)r);
        conn_free(c);
        return NULL;
    }
    char *got = NULL;
    size_t got_len = 0;
    if (sceHttpGetAllResponseHeaders(c->req, &got, &got_len) == 0 && got) {
        c->hdrs = got;
        c->hdr_len = got_len;
    } else {
        c->hdrs = "";
        c->hdr_len = 0;
    }
    return c;
}

https_conn_t *https_open(const char *url, int insecure, long long *length, char *err, size_t errn)
{
    static char cur[URL_MAX], loc[URL_MAX];
    char where[256], v[32];
    *length = -1;
    if (!https_init()) {
        snprintf(err, errn, "the HTTP library did not start");
        return NULL;
    }
    snprintf(cur, sizeof(cur), "%s", url);
    for (int hop = 0; hop <= MAX_HOPS; hop++) {
        https_conn_t *c = open_once(cur, insecure, err, errn);
        if (!c) return NULL;
        if (c->status >= 300 && c->status < 400 && https_header(c->hdrs, c->hdr_len, "Location", loc, sizeof(loc))) {
            conn_free(c);
            if (strncmp(loc, "https://", 8) != 0) {
                snprintf(err, errn, "redirect to a link that is not https");
                return NULL;
            }
            https_url_for_log(loc, where, sizeof(where));
            log_line("https: redirect to %s", where);
            snprintf(cur, sizeof(cur), "%s", loc);
            continue;
        }
        if (c->status < 200 || c->status >= 300) {
            url_host(cur, where, sizeof(where));
            snprintf(err, errn, "%s answered HTTP %d", where, c->status);
            conn_free(c);
            return NULL;
        }
        if (https_header(c->hdrs, c->hdr_len, "Content-Length", v, sizeof(v))) *length = strtoll(v, NULL, 10);
        return c;
    }
    snprintf(err, errn, "more than %d redirects", MAX_HOPS);
    return NULL;
}

int https_read(https_conn_t *c, void *buf, size_t n)
{
    int r = sceHttpReadData(c->req, buf, n);
    return r < 0 ? -1 : r;
}

void https_close(https_conn_t *c)
{
    if (c) conn_free(c);
}

#else

struct https_conn {
    int unused;
};

int https_init(void)
{
    return 0;
}

https_conn_t *https_open(const char *url, int insecure, long long *length, char *err, size_t errn)
{
    (void)url;
    (void)insecure;
    *length = -1;
    snprintf(err, errn, "the PC build has no HTTPS");
    return NULL;
}

int https_read(https_conn_t *c, void *buf, size_t n)
{
    (void)c;
    (void)buf;
    (void)n;
    return -1;
}

void https_close(https_conn_t *c)
{
    (void)c;
}

#endif
