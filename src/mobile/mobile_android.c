/* SPDX-License-Identifier: MIT */
/* The C side of WhiteRoomActivity.java. Sources: JNI specification. */
#include "mobile.h"

#include <jni.h>

#include "ie/ie_http.h"

static jclass g_class, g_http; /* global references; app threads cannot look classes up */
static jmethodID g_pick, g_export, g_leave, g_kept, g_save, g_load, g_open, g_status, g_read, g_close, g_stop, g_error;
static Uint32 g_event;
static char g_dir[1024];

static JNIEnv *env(void) { return (JNIEnv *)SDL_GetAndroidJNIEnv(); }

/* True when Java threw something, which is then cleared. */
static bool threw(JNIEnv *e) {
    if (!(*e)->ExceptionCheck(e)) return false;
    (*e)->ExceptionDescribe(e);
    (*e)->ExceptionClear(e);
    return true;
}

/* Java's own UTF-8 differs from the real one for emoji and the like, so
 * text crosses as bytes. */
static jbyteArray bytes(JNIEnv *e, const void *p, size_t n) {
    jbyteArray a = (*e)->NewByteArray(e, (jsize)n);
    if (a) (*e)->SetByteArrayRegion(e, a, 0, (jsize)n, (const jbyte *)p);
    return a;
}
static jbyteArray text(JNIEnv *e, const char *s) { return bytes(e, s, SDL_strlen(s)); }

static char *copy(JNIEnv *e, jbyteArray a) {
    if (!a) return NULL;
    const jsize n = (*e)->GetArrayLength(e, a);
    char *s = (char *)SDL_malloc((size_t)n + 1);
    if (!s) return NULL;
    (*e)->GetByteArrayRegion(e, a, 0, n, (jbyte *)s);
    s[n] = 0;
    return s;
}

/* ---- network ---- */

static bool http_send(const ie_http_request *r, int *status, bool (*take)(const void *, size_t, void *), void *user,
                      char *err, size_t errlen) {
    JNIEnv *e = env();
    bool ok = false;
    if (r->body_len > 0x7FFFFFF7 || (*e)->PushLocalFrame(e, 32 + r->header_count) != 0) {
        threw(e);
        SDL_snprintf(err, errlen, "The request is too large.");
        return false;
    }
    ie_buf lines;
    SDL_zero(lines);
    for (int i = 0; i < r->header_count; i++) {
        ie_buf_append(&lines, r->headers[i], SDL_strlen(r->headers[i]));
        ie_buf_append(&lines, "\n", 1);
    }
    jobject call = NULL;
    if (!lines.failed)
        call = (*e)->CallStaticObjectMethod(e, g_http, g_open, text(e, r->method), text(e, r->url),
                                            bytes(e, lines.data ? lines.data : (const uint8_t *)"", lines.len),
                                            r->body ? bytes(e, r->body, r->body_len) : NULL,
                                            (jint)(r->timeout_s > 0 ? r->timeout_s : 600), (jboolean)r->follow,
                                            (jboolean)(r->sink == NULL));
    ie_buf_free(&lines);
    if (threw(e) || !call)
        SDL_snprintf(err, errlen, "The request could not be sent.");
    else {
        *status = (*e)->CallIntMethod(e, call, g_status);
        jbyteArray part = (*e)->NewByteArray(e, 65536);
        uint8_t *buf = (uint8_t *)SDL_malloc(65536);
        ok = *status > 0 && part && buf;
        bool taken = true;
        while (ok) {
            const jint n = (*e)->CallIntMethod(e, call, g_read, part);
            if (threw(e) || n < -1) {
                ok = false;
                break;
            }
            if (n < 0) break;
            (*e)->GetByteArrayRegion(e, part, 0, n, (jbyte *)buf);
            if (!take(buf, (size_t)n, user)) {
                ok = taken = false;
                break;
            }
        }
        SDL_free(buf);
        if (!ok) {
            char *why = copy(e, (jbyteArray)(*e)->CallObjectMethod(e, call, g_error));
            threw(e);
            SDL_snprintf(err, errlen, "%s",
                         !taken          ? "Stopped, or the answer is too large."
                         : why && why[0] ? why
                                         : "The connection failed.");
            SDL_free(why);
        }
        (*e)->CallVoidMethod(e, call, g_close);
        threw(e);
    }
    (*e)->PopLocalFrame(e, NULL);
    return ok;
}

static void http_stop(void) {
    JNIEnv *e = env();
    (*e)->CallStaticVoidMethod(e, g_http, g_stop);
    threw(e);
}

/* ---- the rest ---- */

const char *mobile_data_dir(void) { return g_dir; }

/* Providers read this file with plain C calls, which cannot see into the
 * package, so it is copied out. */
static void unpack(const char *name) {
    char path[1200];
    size_t n = 0;
    void *data = SDL_LoadFile(name, &n); /* from the package's assets */
    SDL_snprintf(path, sizeof path, "%s/%s", g_dir, name);
    if (data && !SDL_SaveFile(path, data, n)) SDL_Log("%s: %s", path, SDL_GetError());
    SDL_free(data);
}

void mobile_init(void) {
    JNIEnv *e = env();
    jobject activity = (jobject)SDL_GetAndroidActivity();
    jclass c = (*e)->GetObjectClass(e, activity);
    g_class = (jclass)(*e)->NewGlobalRef(e, c);
    g_pick = (*e)->GetStaticMethodID(e, c, "pick", "()V");
    g_export = (*e)->GetStaticMethodID(e, c, "export", "([B[B)Z");
    g_kept = (*e)->GetStaticMethodID(e, c, "kept", "()V");
    g_leave = (*e)->GetStaticMethodID(e, c, "leave", "()V");
    g_save = (*e)->GetStaticMethodID(e, c, "secretSave", "([B[B)Z");
    g_load = (*e)->GetStaticMethodID(e, c, "secretLoad", "([B)[B");
    /* Ask the app's own class loader through a method: FindClass only knows
     * the system's classes on this thread. */
    jclass h = (jclass)(*e)->CallStaticObjectMethod(e, c,
                                                    (*e)->GetStaticMethodID(e, c, "httpClass", "()Ljava/lang/Class;"));
    g_http = (jclass)(*e)->NewGlobalRef(e, h);
    g_open = (*e)->GetStaticMethodID(e, h, "open", "([B[B[B[BIZZ)Lio/github/isnotnullable/whiteroom/HttpCall;");
    g_stop = (*e)->GetStaticMethodID(e, h, "stop", "()V");
    g_status = (*e)->GetMethodID(e, h, "status", "()I");
    g_read = (*e)->GetMethodID(e, h, "read", "([B)I");
    g_error = (*e)->GetMethodID(e, h, "error", "()[B");
    g_close = (*e)->GetMethodID(e, h, "close", "()V");
    (*e)->DeleteLocalRef(e, h);
    (*e)->DeleteLocalRef(e, c);
    (*e)->DeleteLocalRef(e, activity);
    ie_http_set_backend(http_send, http_stop);

    char *pref = SDL_GetPrefPath(NULL, "White Room");
    SDL_strlcpy(g_dir, pref ? pref : "", sizeof g_dir);
    SDL_free(pref);
    const size_t n = SDL_strlen(g_dir);
    if (n > 1 && g_dir[n - 1] == '/') g_dir[n - 1] = 0;
    unpack("ai_models.json");
    static const char *const GRAPHS[] = { "graphs/realesr-general-x4v3.graph.onnx",
                                          "graphs/RealESRGAN_x4plus.graph.onnx", "graphs/Real_HAT_GAN_SRx4.graph.onnx",
                                          "graphs/Real_HAT_GAN_sharper.graph.onnx" };
    char dir[1200];
    SDL_snprintf(dir, sizeof dir, "%s/graphs", g_dir);
    SDL_CreateDirectory(dir);
    for (size_t i = 0; i < SDL_arraysize(GRAPHS); i++) unpack(GRAPHS[i]);
    (*e)->CallStaticVoidMethod(e, g_class, (*e)->GetStaticMethodID(e, g_class, "ready", "()V"));
    threw(e);
}

void mobile_pick(SDL_Window *win, Uint32 event) {
    (void)win;
    g_event = event;
    JNIEnv *e = env();
    (*e)->CallStaticVoidMethod(e, g_class, g_pick);
    threw(e);
}

/* Called on Java's side once a file was chosen and copied, or not. */
JNIEXPORT void JNICALL Java_io_github_isnotnullable_whiteroom_WhiteRoomActivity_picked(JNIEnv *e, jclass c,
                                                                                       jbyteArray path,
                                                                                       jboolean failed);
JNIEXPORT void JNICALL Java_io_github_isnotnullable_whiteroom_WhiteRoomActivity_picked(JNIEnv *e, jclass c,
                                                                                       jbyteArray path,
                                                                                       jboolean failed) {
    (void)c;
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = g_event;
    ev.user.data1 = copy(e, path);
    ev.user.data2 = failed ? (void *)g_dir : NULL;
    SDL_PushEvent(&ev);
}

/* Another app sent a picture here. */
JNIEXPORT void JNICALL Java_io_github_isnotnullable_whiteroom_WhiteRoomActivity_received(JNIEnv *e, jclass c,
                                                                                         jbyteArray path);
JNIEXPORT void JNICALL Java_io_github_isnotnullable_whiteroom_WhiteRoomActivity_received(JNIEnv *e, jclass c,
                                                                                         jbyteArray path) {
    (void)c;
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = SDL_EVENT_DROP_FILE;
    ev.drop.data = copy(e, path); /* SDL frees only what it made, so these few bytes stay */
    SDL_PushEvent(&ev);
}

bool mobile_export(SDL_Window *win, const char *path, const char *mime) {
    (void)win;
    JNIEnv *e = env();
    jbyteArray p = text(e, path), m = text(e, mime);
    const bool ok = (*e)->CallStaticBooleanMethod(e, g_class, g_export, p, m);
    (*e)->DeleteLocalRef(e, p);
    (*e)->DeleteLocalRef(e, m);
    return !threw(e) && ok;
}

void mobile_keeping(void) {} /* the activity waits by itself */
void mobile_kept(void) {
    JNIEnv *e = env();
    (*e)->CallStaticVoidMethod(e, g_class, g_kept);
    threw(e);
}
void mobile_leave(SDL_Window *win) {
    (void)win;
    JNIEnv *e = env();
    (*e)->CallStaticVoidMethod(e, g_class, g_leave);
    threw(e);
}

bool mobile_secret_save(const char *name, const char *value) {
    JNIEnv *e = env();
    jbyteArray n = text(e, name), v = value ? text(e, value) : NULL;
    const bool ok = (*e)->CallStaticBooleanMethod(e, g_class, g_save, n, v);
    (*e)->DeleteLocalRef(e, n);
    if (v) (*e)->DeleteLocalRef(e, v);
    return !threw(e) && ok;
}

bool mobile_secret_load(const char *name, char *out, size_t cap) {
    JNIEnv *e = env();
    jbyteArray n = text(e, name), v = (jbyteArray)(*e)->CallStaticObjectMethod(e, g_class, g_load, n);
    char *s = threw(e) ? NULL : copy(e, v);
    const bool ok = s && s[0] && SDL_strlen(s) < cap;
    if (ok) SDL_strlcpy(out, s, cap);
    if (s) SDL_memset(s, 0, SDL_strlen(s));
    SDL_free(s);
    (*e)->DeleteLocalRef(e, n);
    if (v) (*e)->DeleteLocalRef(e, v);
    return ok;
}
