#ifndef HTTPS_H
#define HTTPS_H

#include <stddef.h>

/* HTTPS GETs through the console's own libSceHttp, for the update check (update.c). The PC build
 * has no HTTPS: every request fails there. */

typedef struct https_conn https_conn_t;

/* Starts the HTTP library and loads the embedded root certificates, once. Returns 1 when ready. */
int https_init(void);

/* Sends a GET to url, following redirects to https links. insecure accepts any certificate.
 * *length gets Content-Length, -1 when not sent. Returns NULL with err set when there is no
 * answer or the answer is not 2xx. */
https_conn_t *https_open(const char *url, int insecure, long long *length, char *err, size_t errn);

/* Reads up to n bytes of the body: how many, 0 at its end, -1 on an error. */
int https_read(https_conn_t *c, void *buf, size_t n);

/* Ends the request. */
void https_close(https_conn_t *c);

/* url without its query, which may carry a signature, for the log. */
void https_url_for_log(const char *url, char *out, size_t n);

/* The value of header name in a block of "Name: value" lines. Returns 1 if found. */
int https_header(const char *headers, size_t len, const char *name, char *out, size_t n);

#endif /* HTTPS_H */
