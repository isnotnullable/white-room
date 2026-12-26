/* SPDX-License-Identifier: MIT */
#include "clipboard.h"

#include <stdlib.h>
#include <SDL3/SDL.h>

#include "files.h"
#include "ie/ie_composite.h"
#include "ie/ie_edit.h"
#include "ie/ie_export.h"
#include "ie/ie_io.h"

#define MAX_FILES 32

static struct {
    clip_image im;
    bool off;  /* only inside this program */
    bool ours; /* the system's clipboard holds `im` */
} g;

const clip_image *clipboard_image(void) { return g.im.px ? &g.im : NULL; }
bool clipboard_shared(void) { return !g.off; }

/* What was copied with 8 bits per channel, which every program can read. NULL
 * when there is none or no memory. free() it unless it is g.im.px itself. */
static uint8_t *plain_pixels(void) {
    const size_t n = (size_t)g.im.w * (size_t)g.im.h;
    if (!g.im.px || (g.im.fmt == IE_FMT_RGBA8 && !g.im.profile)) return (uint8_t *)g.im.px;
    uint8_t *p = (uint8_t *)malloc(n * 4);
    if (p && g.im.profile) {
        ie_convert *c = ie_convert_new(g.im.profile, g.im.fmt, NULL, IE_FMT_RGBA8, IE_INTENT_RELATIVE, true);
        if (c)
            ie_convert_row(c, p, g.im.px, n);
        else {
            free(p);
            p = NULL;
        }
        ie_convert_free(c);
    } else if (p)
        ie_rgba_convert(IE_FMT_RGBA8, p, g.im.fmt, g.im.px, n);
    return p;
}

/* ---- the system's side ---- */

static bool sys_offer(bool keep_here); /* sets g.ours */
static void sys_withdraw(void);
static bool sys_any(void);
typedef struct taker {                          /* who gets what is on the clipboard */
    ie_doc *into;                               /* as layers of this document, */
    ie_doc *made;                               /* or, when that is NULL, as a new one */
    void (*file)(void *user, const char *path); /* and then this gets the files */
    void *user;
} taker;
static clip_result sys_import(taker *t, char *note, size_t cap);
static void sys_quit(void);

static bool take_picture(taker *t, const uint8_t *data, size_t len, bool dib, char *note, size_t cap) {
    if (t->into)
        return dib ? ie_io_import_dib(t->into, data, len, "Pasted", note, cap)
                   : ie_io_import_layer(t->into, data, len, "Pasted", note, cap);
    t->made = dib ? ie_io_decode_dib(data, len, "Pasted", note, cap)
                  : ie_io_decode(data, len, "Pasted", NULL, note, cap);
    return t->made != NULL;
}

/* Adds each file that is an image. False when none was, with the reason. */
typedef struct file_count {
    int tried, added;
    char why[400];
} file_count;
static void add_file(taker *t, const char *path, file_count *c) {
    char err[400] = "";
    if (c->tried++ >= MAX_FILES) return;
    if (!t->into) {
        t->file(t->user, path);
        c->added++;
        return;
    }
    if (app_import_layer(t->into, path, err, sizeof err)) c->added++;
    if (err[0]) SDL_strlcpy(c->why, err, sizeof c->why);
}
static clip_result files_done(const file_count *c, char *note, size_t cap) {
    if (!c->tried) return CLIP_NOTHING;
    if (c->added && c->added < c->tried)
        SDL_snprintf(note, cap, "%d of %d files were added. %s", c->added, c->tried, c->why);
    else
        SDL_strlcpy(note, c->why, cap);
    return c->added ? CLIP_PASTED : CLIP_FAILED;
}

#if defined(_WIN32)
/* SDL offers one picture format at a time, but some programs read only PNG and
 * others only bitmaps, so this talks to Windows itself. */
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <shellapi.h>

static HWND g_win; /* owns the clipboard's content; never visible */

static UINT png_format(void) {
    static UINT f;
    if (!f) f = RegisterClipboardFormatW(L"PNG");
    return f;
}

static bool open_clipboard(void) {
    for (int i = 0; i < 10; i++) { /* another program may have it open */
        if (OpenClipboard(g_win)) return true;
        Sleep(10);
    }
    return false;
}

static HANDLE render(UINT format) {
    const clip_image *im = &g.im;
    HANDLE m = NULL;
    void *p;
    uint8_t *rgba = plain_pixels();
    if (!rgba) return NULL;
    if (format == CF_DIB) {
        m = GlobalAlloc(GMEM_MOVEABLE, ie_dib_size(im->w, im->h));
        if (m && (p = GlobalLock(m)) != NULL) {
            ie_dib_write(rgba, im->w, im->h, (uint8_t *)p);
            GlobalUnlock(m);
        }
    } else if (format == png_format()) {
        ie_buf b;
        SDL_zero(b);
        if (ie_write_png(rgba, im->w, im->h, &b)) m = GlobalAlloc(GMEM_MOVEABLE, b.len);
        if (m && (p = GlobalLock(m)) != NULL) {
            SDL_memcpy(p, b.data, b.len);
            GlobalUnlock(m);
        }
        ie_buf_free(&b);
    }
    if (rgba != im->px) free(rgba);
    return m;
}

static void render_into(UINT format) {
    HANDLE m = render(format);
    if (m && !SetClipboardData(format, m)) GlobalFree(m);
}

static LRESULT CALLBACK on_message(HWND win, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_RENDERFORMAT: render_into((UINT)wp); return 0;
    case WM_RENDERALLFORMATS: /* the program ends */
        if (OpenClipboard(win)) {
            if (GetClipboardOwner() == win) {
                render_into(png_format());
                render_into(CF_DIB);
            }
            CloseClipboard();
        }
        return 0;
    case WM_DESTROYCLIPBOARD: g.ours = false; return 0;
    default: return DefWindowProcW(win, msg, wp, lp);
    }
}

static bool sys_offer(bool keep_here) {
    if (!g_win) {
        WNDCLASSW c;
        SDL_zero(c);
        c.lpfnWndProc = on_message;
        c.hInstance = GetModuleHandleW(NULL);
        c.lpszClassName = L"WhiteRoomClipboard";
        RegisterClassW(&c);
        g_win = CreateWindowExW(0, c.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, c.hInstance, NULL);
        if (!g_win) return false;
    }
    if (!open_clipboard()) return false;
    EmptyClipboard(); /* g_win owns it now */
    /* No data yet: Windows sends WM_RENDERFORMAT when somebody wants it. */
    SetClipboardData(png_format(), NULL);
    SetClipboardData(CF_DIB, NULL);
    if (keep_here) {
        HANDLE m = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
        const UINT f = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
        if (m && !SetClipboardData(f, m)) GlobalFree(m);
    }
    g.ours = GetClipboardOwner() == g_win;
    CloseClipboard();
    return g.ours;
}

static void sys_withdraw(void) {
    if (!g.ours || !open_clipboard()) return;
    if (GetClipboardOwner() == g_win) EmptyClipboard();
    CloseClipboard();
    g.ours = false;
}

/* In the order of preference. Browsers use the longer names. */
static UINT picture_format(int i) {
    static const wchar_t *const NAME[] = { L"PNG", L"image/png", L"JFIF", L"image/jpeg" };
    static UINT f[SDL_arraysize(NAME)];
    if (i >= (int)SDL_arraysize(NAME))
        return i == (int)SDL_arraysize(NAME) ? CF_DIBV5 : i == (int)SDL_arraysize(NAME) + 1 ? CF_DIB : 0;
    if (!f[i]) f[i] = RegisterClipboardFormatW(NAME[i]);
    return f[i];
}

static bool sys_any(void) {
    UINT f;
    for (int i = 0; (f = picture_format(i)) != 0; i++)
        if (IsClipboardFormatAvailable(f)) return true;
    return IsClipboardFormatAvailable(CF_HDROP);
}

static clip_result import_files(taker *t, char *note, size_t cap) {
    /* Take the names first: reading the files can take a while. */
    char *path[MAX_FILES];
    int n = 0, all = 0;
    if (!open_clipboard()) return CLIP_NOTHING;
    HDROP drop = (HDROP)GetClipboardData(CF_HDROP);
    if (drop) {
        all = (int)DragQueryFileW(drop, 0xFFFFFFFFu, NULL, 0);
        for (int i = 0; i < all && n < MAX_FILES; i++) {
            const UINT len = DragQueryFileW(drop, (UINT)i, NULL, 0) + 1;
            wchar_t *w = (wchar_t *)SDL_malloc(len * sizeof *w);
            if (w && DragQueryFileW(drop, (UINT)i, w, len) &&
                (path[n] = SDL_iconv_string("UTF-8", "UTF-16LE", (const char *)w, len * sizeof *w)) != NULL)
                n++;
            SDL_free(w);
        }
    }
    CloseClipboard();
    file_count c;
    SDL_zero(c);
    for (int i = 0; i < n; i++) {
        add_file(t, path[i], &c);
        SDL_free(path[i]);
    }
    c.tried = SDL_max(c.tried, all);
    return files_done(&c, note, cap);
}

static clip_result sys_import(taker *t, char *note, size_t cap) {
    clip_result r = CLIP_NOTHING;
    UINT f;
    bool files_only = IsClipboardFormatAvailable(CF_HDROP);
    for (int i = 0; files_only && (f = picture_format(i)) != 0; i++)
        if (IsClipboardFormatAvailable(f)) files_only = false;
    if (files_only) return import_files(t, note, cap);
    if (!sys_any()) return CLIP_NOTHING;
    if (!open_clipboard()) {
        SDL_strlcpy(note, "Another program is using the clipboard. Try again.", cap);
        return CLIP_FAILED;
    }
    for (int i = 0; r != CLIP_PASTED && (f = picture_format(i)) != 0; i++) {
        HANDLE m = IsClipboardFormatAvailable(f) ? GetClipboardData(f) : NULL;
        const size_t len = m ? GlobalSize(m) : 0;
        const uint8_t *p = len ? (const uint8_t *)GlobalLock(m) : NULL;
        if (!p) continue;
        const bool dib = f == CF_DIB || f == CF_DIBV5;
        const bool ok = take_picture(t, p, len, dib, note, cap);
        GlobalUnlock(m);
        r = ok ? CLIP_PASTED : CLIP_FAILED;
    }
    CloseClipboard();
    return r;
}

static void sys_quit(void) {
    if (g_win) DestroyWindow(g_win); /* asks for the picture, so that it outlives the program */
    g_win = NULL;
}

#else

static ie_buf g_png; /* the encoded picture, once somebody asked */

static const void *SDLCALL provide(void *user, const char *mime, size_t *size) {
    (void)user;
    *size = 0;
    if (!g.im.px || !mime || SDL_strcmp(mime, "image/png") != 0) return NULL;
    if (!g_png.len) {
        uint8_t *rgba = plain_pixels();
        const bool ok = rgba && ie_write_png(rgba, g.im.w, g.im.h, &g_png);
        if (rgba != g.im.px) free(rgba);
        if (!ok) {
            ie_buf_free(&g_png);
            return NULL;
        }
    }
    *size = g_png.len;
    return g_png.data;
}

/* Something else is on the clipboard now. */
static void SDLCALL replaced(void *user) {
    (void)user;
    g.ours = false;
    ie_buf_free(&g_png);
}

static bool sys_offer(bool keep_here) {
    static const char *const MIME[] = { "image/png" };
    (void)keep_here;
    /* Calls replaced() for what we offered before. */
    if (!SDL_SetClipboardData(provide, replaced, NULL, MIME, SDL_arraysize(MIME))) return false;
    g.ours = true;
    return true;
}

static void sys_withdraw(void) {
    if (g.ours) SDL_ClearClipboardData();
    g.ours = false;
}

static const char *const PICTURES[] = { "image/png",      "image/tiff", "image/webp", "image/bmp",    "image/x-bmp",
                                        "image/x-ms-bmp", "image/jpeg", "image/gif",  "image/svg+xml" };
#  define FILE_LIST "text/uri-list"

/* Only looks at the names of the formats. SDL_HasClipboardData may fetch it all. */
static bool offered(char **types, const char *want) {
    for (; types && *types; types++)
        if (!SDL_strcmp(*types, want)) return true;
    return false;
}

static bool sys_any(void) {
    char **types = SDL_GetClipboardMimeTypes(NULL);
    bool any = offered(types, FILE_LIST);
    for (size_t i = 0; i < SDL_arraysize(PICTURES); i++) any = any || offered(types, PICTURES[i]);
    SDL_free(types);
    return any;
}

static int hex(char c) {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}

/* "file:///a%20b" or "file://host/a%20b" becomes "/a b", in place. */
static char *local_path(char *uri) {
    if (SDL_strncmp(uri, "file://", 7) != 0) return NULL;
    char *path = SDL_strchr(uri + 7, '/'), *o = path;
    for (const char *s = path; s && *s; s++) {
        const int hi = *s == '%' ? hex(s[1]) : -1, lo = hi >= 0 ? hex(s[2]) : -1;
        if (lo >= 0) {
            *o++ = (char)(hi << 4 | lo);
            s += 2;
        } else
            *o++ = *s;
    }
    if (o) *o = 0;
    return path;
}

static clip_result sys_import(taker *t, char *note, size_t cap) {
    char **types = SDL_GetClipboardMimeTypes(NULL);
    clip_result r = CLIP_NOTHING;
    /* Files come first: the Mac's Finder adds a picture of the file's icon. */
    if (offered(types, FILE_LIST)) {
        size_t len = 0;
        char *data = (char *)SDL_GetClipboardData(FILE_LIST, &len), *text = data ? SDL_strndup(data, len) : NULL,
             *rest = NULL;
        file_count c;
        SDL_zero(c);
        for (char *line = text ? SDL_strtok_r(text, "\r\n", &rest) : NULL; line;
             line = SDL_strtok_r(NULL, "\r\n", &rest)) {
            const char *path = local_path(line);
            if (path) add_file(t, path, &c);
        }
        SDL_free(text);
        SDL_free(data);
        r = files_done(&c, note, cap);
    }
    for (size_t i = 0; r != CLIP_PASTED && i < SDL_arraysize(PICTURES); i++) {
        size_t len = 0;
        void *data = offered(types, PICTURES[i]) ? SDL_GetClipboardData(PICTURES[i], &len) : NULL;
        if (data && len) r = take_picture(t, (const uint8_t *)data, len, false, note, cap) ? CLIP_PASTED : CLIP_FAILED;
        SDL_free(data);
    }
    SDL_free(types);
    return r;
}

static void sys_quit(void) { sys_withdraw(); }

#endif

/* ---- both sides together ---- */

bool clipboard_put(void *px, ie_format fmt, int x, int y, int w, int h, const ie_profile *profile, bool keep_here) {
    void *old = g.im.px;
    ie_profile_unref(g.im.profile);
    g.im = (clip_image){ px, fmt, x, y, w, h, ie_profile_ref(profile), keep_here };
    free(old);
    return g.off || sys_offer(keep_here);
}

clip_result clipboard_import(ie_doc *d, char *note, size_t cap) {
    note[0] = 0;
    taker t = { d, NULL, NULL, NULL };
    return g.off || g.ours ? CLIP_NOTHING : sys_import(&t, note, cap);
}

/* The pixels of this program as a document of their own size. */
static ie_doc *own_doc(void) {
    ie_layer_props p;
    SDL_zero(p);
    SDL_strlcpy(p.name, "Pasted", sizeof p.name);
    p.opacity = 1;
    p.visible = true;
    ie_doc *d = ie_doc_new(g.im.w, g.im.h);
    if (d && !(ie_doc_load_format(d, g.im.fmt) && ie_doc_load_profile(d, g.im.profile) &&
               ie_doc_load_entry_px(d, IE_LAYER_RASTER, 0, &p, 0, 0, g.im.w, g.im.h, g.im.fmt, g.im.px))) {
        ie_doc_free(d);
        d = NULL;
    }
    if (d) {
        ie_doc_set_srgb_blending(d, g.im.fmt != IE_FMT_RGBA32F); /* as for new images */
        ie_doc_set_local_only(d, g.im.keep_here);
    }
    return d;
}

clip_result clipboard_open(ie_doc **made, void (*file)(void *, const char *), void *user, char *note, size_t cap) {
    note[0] = 0;
    *made = NULL;
    taker t = { NULL, NULL, file, user };
    const clip_result r = g.off || g.ours ? CLIP_NOTHING : sys_import(&t, note, cap);
    if (r == CLIP_NOTHING && g.im.px) {
        *made = own_doc();
        if (!*made) SDL_strlcpy(note, "There is not enough memory for another image.", cap);
        return *made ? CLIP_PASTED : CLIP_FAILED;
    }
    *made = t.made;
    return r;
}

bool clipboard_any(void) { return g.im.px || (!g.off && sys_any()); }

void clipboard_share(bool on) {
    if (on == !g.off) return;
    g.off = !on;
    if (!on) sys_withdraw();
}

void clipboard_quit(void) {
    sys_quit();
    free(g.im.px);
    ie_profile_unref(g.im.profile);
    SDL_zero(g);
}
