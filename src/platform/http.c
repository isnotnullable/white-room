/* SPDX-License-Identifier: MIT */
/* Sources: libcurl easy interface and WinHTTP documentation, RFC 3986. */
#include "ie/ie_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ie/ie_platform.h"

#define MAX_CONTENT ((size_t)1 << 30)

/* ---- URLs ---- */

bool ie_url_host(const char *url, char *out, size_t cap) {
    const char *p = strstr(url, "://");
    if (!p) return false;
    p += 3;
    size_t len = strcspn(p, "/?#\\");
    for (size_t i = len; i > 0; i--)
        if (p[i - 1] == '@') {
            p += i;
            len -= i;
            break;
        }
    if (len > 0 && p[0] == '[') {
        const char *e = (const char *)memchr(p, ']', len);
        if (!e) return false;
        len = (size_t)(e - p) + 1;
    } else {
        const char *colon = (const char *)memchr(p, ':', len);
        if (colon) len = (size_t)(colon - p);
    }
    if (len == 0 || len >= cap) return false;
    for (size_t i = 0; i < len; i++) out[i] = (char)(p[i] >= 'A' && p[i] <= 'Z' ? p[i] + 32 : p[i]);
    out[len] = 0;
    return true;
}

bool ie_url_is_local(const char *url) {
    char h[256];
    if (!ie_url_host(url, h, sizeof h)) return false;
    if (strcmp(h, "localhost") == 0 || strcmp(h, "[::1]") == 0) return true;
    /* 127.0.0.0/8, but not a name such as 127.example.com */
    if (strncmp(h, "127.", 4) != 0) return false;
    int dots = 0;
    for (const char *p = h; *p; p++) {
        if (*p == '.')
            dots++;
        else if (*p < '0' || *p > '9')
            return false;
    }
    return dots == 3;
}

static bool scheme_ok(const char *url, char *err, size_t errlen) {
    if (strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0) return true;
    snprintf(err, errlen, "The address has to start with http:// or https://.");
    return false;
}

typedef struct sink_state {
    const ie_http_request *r;
    ie_buf *content;
    bool stopped;
} sink_state;

static bool take(sink_state *s, const void *data, size_t n) {
    if (s->r->sink) {
        if (s->r->sink(data, n, s->r->user)) return true;
        s->stopped = true;
        return false;
    }
    if (s->content->len + n > MAX_CONTENT) return false;
    ie_buf_append(s->content, data, n);
    return !s->content->failed;
}

#if defined(_WIN32)
/* ---- WinHTTP ---- */
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <winhttp.h>
#  ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#    define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#  endif

static wchar_t *wide(const char *s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? (wchar_t *)malloc((size_t)n * sizeof(wchar_t)) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static void explain(char *err, size_t errlen, const char *url) {
    const DWORD e = GetLastError();
    char host[200] = "the server";
    ie_url_host(url, host, sizeof host);
    const char *why = "The connection failed";
    if (e == ERROR_WINHTTP_NAME_NOT_RESOLVED)
        why = "The address was not found";
    else if (e == ERROR_WINHTTP_CANNOT_CONNECT)
        why = "Nothing answers at this address";
    else if (e == ERROR_WINHTTP_TIMEOUT)
        why = "The server took too long to answer";
    else if (e == ERROR_WINHTTP_SECURE_FAILURE)
        why = "The server's security certificate is not valid";
    snprintf(err, errlen, "%s (%s, code %lu).", why, host, (unsigned long)e);
}

bool ie_http_send(const ie_http_request *r, int *status, ie_buf *content, char *err, size_t errlen) {
    if (!scheme_ok(r->url, err, errlen)) return false;
    bool ok = false;
    wchar_t *url = wide(r->url), *method = wide(r->method);
    HINTERNET ses = NULL, con = NULL, req = NULL;
    wchar_t host[256];
    URL_COMPONENTS u;
    sink_state st = { r, content, false };
    memset(&u, 0, sizeof u);
    u.dwStructSize = sizeof u;
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.dwUrlPathLength = (DWORD)-1;
    u.dwExtraInfoLength = (DWORD)-1;
    if (!url || !method || !WinHttpCrackUrl(url, 0, 0, &u)) {
        snprintf(err, errlen, "The address is not valid.");
        goto done;
    }
    const int ms = (r->timeout_s > 0 ? r->timeout_s : 600) * 1000;
    ses = WinHttpOpen(L"WhiteRoom",
                      ie_url_is_local(r->url) ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                      NULL, NULL, 0);
    if (ses) WinHttpSetTimeouts(ses, 30000, 30000, ms, ms);
    con = ses ? WinHttpConnect(ses, host, u.nPort, 0) : NULL;
    /* lpszUrlPath runs on into the query, which is what belongs here. */
    req = con ? WinHttpOpenRequest(con, method, u.lpszUrlPath && u.lpszUrlPath[0] ? u.lpszUrlPath : L"/", NULL, NULL,
                                   NULL, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
              : NULL;
    if (!req) {
        explain(err, errlen, r->url);
        goto done;
    }
    DWORD policy = r->follow ? WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP
                             : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
    for (int i = 0; i < r->header_count; i++) {
        wchar_t *h = wide(r->headers[i]);
        if (h) WinHttpAddRequestHeaders(req, h, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        free(h);
    }
    if (r->body_len > 0x7FFFFFFF) {
        snprintf(err, errlen, "The request is too large.");
        goto done;
    }
    if (!WinHttpSendRequest(req, NULL, 0, (void *)(uintptr_t)r->body, (DWORD)r->body_len, (DWORD)r->body_len, 0) ||
        !WinHttpReceiveResponse(req, NULL)) {
        explain(err, errlen, r->url);
        goto done;
    }
    DWORD code = 0, size = sizeof code;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &code, &size, NULL);
    *status = (int)code;
    for (;;) {
        uint8_t part[65536];
        DWORD got = 0;
        if (!WinHttpReadData(req, part, sizeof part, &got)) {
            explain(err, errlen, r->url);
            goto done;
        }
        if (got == 0) break;
        if (!take(&st, part, got)) {
            snprintf(err, errlen, st.stopped ? "Stopped." : "The answer is too large.");
            goto done;
        }
    }
    ok = true;
done:
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    free(url);
    free(method);
    return ok;
}

#elif defined(IE_MOBILE) && !defined(IE_PHONE_PREVIEW)
/* ---- the app's own ---- */

static ie_http_backend g_send;
static void (*g_stop)(void);

void ie_http_set_backend(ie_http_backend send, void (*stop)(void)) {
    g_send = send;
    g_stop = stop;
}
void ie_http_stop(void) {
    if (g_stop) g_stop();
}

static bool pass_on(const void *data, size_t n, void *user) { return take((sink_state *)user, data, n); }

bool ie_http_send(const ie_http_request *r, int *status, ie_buf *content, char *err, size_t errlen) {
    if (!scheme_ok(r->url, err, errlen)) return false;
    if (!g_send) {
        snprintf(err, errlen, "There is no network connection.");
        return false;
    }
    sink_state st = { r, content, false };
    return g_send(r, status, pass_on, &st, err, errlen);
}

#else
/* ---- libcurl ---- */

void ie_http_set_backend(ie_http_backend send, void (*stop)(void)) {
    (void)send;
    (void)stop;
}
void ie_http_stop(void) {}

/* The few parts of libcurl's stable binary interface used here. */
enum {
    OPT_TIMEOUT = 13,
    OPT_FOLLOWLOCATION = 52,
    OPT_MAXREDIRS = 68,
    OPT_CONNECTTIMEOUT = 78,
    OPT_NOSIGNAL = 99,
    OPT_WRITEDATA = 10001,
    OPT_URL = 10002,
    OPT_PROXY = 10004,
    OPT_ERRORBUFFER = 10010,
    OPT_POSTFIELDS = 10015,
    OPT_USERAGENT = 10018,
    OPT_HTTPHEADER = 10023,
    OPT_CUSTOMREQUEST = 10036,
    OPT_PROTOCOLS = 181,
    OPT_REDIR_PROTOCOLS = 182,
    OPT_WRITEFUNCTION = 20011,
    OPT_POSTFIELDSIZE_LARGE = 30120,
    INFO_RESPONSE_CODE = 0x200002,
    PROTO_HTTP = 1,
    PROTO_HTTPS = 2
};

static struct {
    void *(*init)(void);
    int (*setopt)(void *h, int opt, ...);
    int (*perform)(void *h);
    int (*getinfo)(void *h, int info, ...);
    void (*cleanup)(void *h);
    void *(*slist_append)(void *l, const char *s);
    void (*slist_free)(void *l);
    const char *(*strerror)(int code);
} C;

static bool load_curl(void) {
    static const char *const NAMES[] = {
#  if defined(__APPLE__)
        "/usr/lib/libcurl.4.dylib", "/usr/lib/libcurl.dylib",
#  endif
        "libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.so"
    };
    if (C.init) return true;
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        ie_dynlib *l = ie_dynlib_open(NAMES[i]);
        if (!l) continue;
        const struct {
            void *slot;
            const char *name;
        } WANT[] = { { &C.setopt, "curl_easy_setopt" },        { &C.perform, "curl_easy_perform" },
                     { &C.getinfo, "curl_easy_getinfo" },      { &C.cleanup, "curl_easy_cleanup" },
                     { &C.slist_append, "curl_slist_append" }, { &C.slist_free, "curl_slist_free_all" },
                     { &C.strerror, "curl_easy_strerror" },    { &C.init, "curl_easy_init" } };
        bool all = true;
        for (size_t k = 0; k < sizeof WANT / sizeof WANT[0]; k++) {
            void *s = ie_dynlib_symbol(l, WANT[k].name);
            all = all && s;
            memcpy(WANT[k].slot, &s, sizeof s);
        }
        if (all) return true;
        memset(&C, 0, sizeof C);
        ie_dynlib_close(l);
    }
    return false;
}

static size_t on_data(char *data, size_t size, size_t n, void *user) {
    return take((sink_state *)user, data, size * n) ? size * n : 0;
}

bool ie_http_send(const ie_http_request *r, int *status, ie_buf *content, char *err, size_t errlen) {
    if (!scheme_ok(r->url, err, errlen)) return false;
    if (!load_curl()) {
        snprintf(err, errlen, "Hosted models need libcurl, which is not installed on this system.");
        return false;
    }
    void *h = C.init(), *list = NULL;
    if (!h) {
        snprintf(err, errlen, "Out of memory.");
        return false;
    }
    char detail[256] = "";
    sink_state st = { r, content, false };
    for (int i = 0; i < r->header_count; i++) {
        void *l = C.slist_append(list, r->headers[i]);
        if (l) list = l;
    }
    list = C.slist_append(list, "Expect:"); /* do not wait before sending the body */
    C.setopt(h, OPT_URL, r->url);
    C.setopt(h, OPT_PROTOCOLS, (long)(PROTO_HTTP | PROTO_HTTPS));
    C.setopt(h, OPT_REDIR_PROTOCOLS, (long)PROTO_HTTPS);
    C.setopt(h, OPT_USERAGENT, "WhiteRoom");
    if (ie_url_is_local(r->url)) C.setopt(h, OPT_PROXY, "");
    C.setopt(h, OPT_NOSIGNAL, 1L);
    C.setopt(h, OPT_CONNECTTIMEOUT, 30L);
    C.setopt(h, OPT_TIMEOUT, (long)(r->timeout_s > 0 ? r->timeout_s : 600));
    C.setopt(h, OPT_FOLLOWLOCATION, r->follow ? 1L : 0L);
    C.setopt(h, OPT_MAXREDIRS, 8L);
    C.setopt(h, OPT_HTTPHEADER, list);
    C.setopt(h, OPT_ERRORBUFFER, detail);
    C.setopt(h, OPT_WRITEFUNCTION, on_data);
    C.setopt(h, OPT_WRITEDATA, &st);
    if (r->body) {
        C.setopt(h, OPT_POSTFIELDSIZE_LARGE, (int64_t)r->body_len);
        C.setopt(h, OPT_POSTFIELDS, r->body);
    }
    C.setopt(h, OPT_CUSTOMREQUEST, r->method);
    const int code = C.perform(h);
    long http = 0;
    C.getinfo(h, INFO_RESPONSE_CODE, &http);
    *status = (int)http;
    if (code != 0) {
        char host[200] = "the server";
        ie_url_host(r->url, host, sizeof host);
        snprintf(err, errlen, st.stopped ? "Stopped." : "The connection to %s failed: %s.", host,
                 detail[0] ? detail : C.strerror(code));
    }
    C.slist_free(list);
    C.cleanup(h);
    return code == 0;
}
#endif
