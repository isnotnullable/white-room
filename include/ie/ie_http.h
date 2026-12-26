/* SPDX-License-Identifier: MIT */
#ifndef IE_HTTP_H
#define IE_HTTP_H

#include "ie_io.h"      /* ie_buf */

#ifdef __cplusplus
extern "C" {
#endif

/* Blocking HTTP(S) through what the system has: WinHTTP on Windows, the
 * installed libcurl elsewhere, loaded when first used. Certificates are
 * always checked. */
typedef struct ie_http_request {
    const char        *method;          /* "GET", "POST", "DELETE" */
    const char        *url;             /* http:// or https:// */
    const char *const *headers;         /* "Name: value" */
    int                header_count;
    const void        *body;
    size_t             body_len;
    int                timeout_s;       /* whole request; 0 = 600 */
    bool               follow;          /* follow redirects; never set it when sending a key */
    /* Takes the content instead of the buffer. Return false to stop. */
    bool             (*sink)(const void *data, size_t n, void *user);
    void              *user;
} ie_http_request;

/* True when the server answered at all, whatever the status. */
bool ie_http_send(const ie_http_request *r, int *status, ie_buf *content, char *err, size_t errlen);

/* Phone builds only. The system's network code sits behind a language that
 * this library does not speak, so the app hands in a function. `take` is given
 * the content piece by piece and returns false to stop. */
typedef bool (*ie_http_backend)(const ie_http_request *r, int *status, bool (*take)(const void *data, size_t n, void *user), void *user,
                                char *err, size_t errlen);
void ie_http_set_backend(ie_http_backend send, void (*stop)(void));
/* Cut off the model request that is under way. Downloads go on. */
void ie_http_stop(void);

/* Host part of a URL, without user name and port. */
bool ie_url_host(const char *url, char *out, size_t cap);
/* True when the URL points at this computer. */
bool ie_url_is_local(const char *url);

#ifdef __cplusplus
}
#endif
#endif
