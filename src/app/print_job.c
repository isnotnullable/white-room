/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#  define _XOPEN_SOURCE 700 /* mkstemp */
#  include <stdlib.h>
#  include <unistd.h>
#endif
#include "print_job.h"

/* The part of the picture that lands on the page, at a density that suits the
 * printer: `device` in dots per inch, or 0 when that is not known, and then
 * nothing is enlarged. More than 600 dots per inch are of no use in a picture. */
static bool page_picture(print_job *job, const ie_print_place *at, double device, ie_image *out) {
    double want = at->dpi <= 300 ? 300 : 600;
    if (device > 0 && device < want) want = device;
    if (at->sw != job->im.w || at->sh != job->im.h) {
        ie_image part;
        if (!ie_image_window(&part, &job->im, at->sx, at->sy, at->sw, at->sh, false)) return false;
        ie_image_free(&job->im);
        job->im = part;
    }
    const bool shrink = at->dpi > want * 1.01, grow = device > 0 && !job->hard && at->dpi < want * 0.99;
    if (!shrink && !grow) {
        *out = job->im;
        SDL_zero(job->im);
        return true;
    }
    double w = SDL_max(1.0, at->pw / 25.4 * want), h = SDL_max(1.0, at->ph / 25.4 * want);
    const double big = SDL_max(SDL_max(w, h) / IE_DOC_MAX_SIDE, SDL_sqrt(w * h / IE_DOC_MAX_PIXELS));
    if (big > 1) {
        w /= big * 1.001;
        h /= big * 1.001;
    }
    const bool ok = ie_image_resize(out, &job->im, SDL_max(1, (int)SDL_lround(w)), SDL_max(1, (int)SDL_lround(h)),
                                    false);
    ie_image_free(&job->im);
    return ok;
}

#if defined(_WIN32)
/* ---- Windows: the system's print dialog and GDI ---- */

#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <commdlg.h>
#  include <cderr.h>
#  include <winspool.h>

bool print_has_dialog(void) { return true; }
int print_list(char *names, size_t cap, int *first) {
    (void)names;
    (void)cap;
    *first = 0;
    return 0;
}

/* Ask the default printer for this paper. What it does not have it leaves out. */
static void choose_paper(HGLOBAL mode, HGLOBAL names, const print_job *job) {
    static const struct {
        const char *name;
        short code;
    } CODES[] = { { "A2", 66 },
                  { "A3", DMPAPER_A3 },
                  { "A4", DMPAPER_A4 },
                  { "A5", DMPAPER_A5 },
                  { "A6", 70 },
                  { "B4", DMPAPER_ENV_B4 },
                  { "B5", DMPAPER_ENV_B5 }, /* DMPAPER_B4 and B5 are the Japanese sizes */
                  { "Letter", DMPAPER_LETTER },
                  { "Legal", DMPAPER_LEGAL },
                  { "Tabloid", DMPAPER_TABLOID } };
    DEVMODEW *m = (DEVMODEW *)GlobalLock(mode);
    const DEVNAMES *n = names ? (const DEVNAMES *)GlobalLock(names) : NULL;
    const ie_paper *p = ie_paper_at(job->paper);
    if (m && p) {
        m->dmOrientation = job->landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
        m->dmPaperSize = DMPAPER_USER;
        for (size_t i = 0; i < SDL_arraysize(CODES); i++)
            if (!SDL_strcmp(CODES[i].name, p->name)) m->dmPaperSize = CODES[i].code;
        m->dmFields = (m->dmFields & ~(DWORD)(DM_FORMNAME | DM_PAPERLENGTH | DM_PAPERWIDTH)) | DM_ORIENTATION |
                      DM_PAPERSIZE;
        if (m->dmPaperSize == DMPAPER_USER) {
            m->dmPaperWidth = (short)SDL_lround(p->w * 10);
            m->dmPaperLength = (short)SDL_lround(p->h * 10);
            m->dmFields |= DM_PAPERLENGTH | DM_PAPERWIDTH;
        }
        HANDLE printer;
        wchar_t *device = n ? (wchar_t *)n + n->wDeviceOffset : NULL;
        if (device && OpenPrinterW(device, &printer, NULL)) {
            DocumentPropertiesW(NULL, printer, device, m, m, DM_IN_BUFFER | DM_OUT_BUFFER);
            ClosePrinter(printer);
        }
    }
    if (n) GlobalUnlock(names);
    if (m) GlobalUnlock(mode);
}

/* Bands keep the memory that a driver needs at once small. */
static bool draw(HDC dc, const ie_image *im, double x, double y, double w, double h) {
    enum { BAND = 256 };
    const size_t row = ((size_t)im->w * 3 + 3) & ~(size_t)3;
    uint8_t *buf = (uint8_t *)SDL_malloc(row * BAND);
    if (!buf) {
        SetLastError(ERROR_OUTOFMEMORY);
        return false;
    }
    const int left = (int)SDL_lround(x), right = SDL_max(left + 1, (int)SDL_lround(x + w));
    bool ok = true;
    SetStretchBltMode(dc, COLORONCOLOR);
    for (int from = 0; ok && from < im->h; from += BAND) {
        const int rows = SDL_min(BAND, im->h - from);
        const int top = (int)SDL_lround(y + h * from / im->h), bottom = (int)SDL_lround(y + h * (from + rows) / im->h);
        if (bottom <= top) continue;
        for (int j = 0; j < rows; j++) { /* bitmaps start at the bottom, in BGR */
            const uint8_t *s = im->px + (size_t)(from + rows - 1 - j) * (size_t)im->w * 4;
            uint8_t *d = buf + (size_t)j * row;
            for (int i = 0; i < im->w; i++, s += 4, d += 3) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
            }
        }
        BITMAPINFO bi;
        SDL_zero(bi);
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = im->w;
        bi.bmiHeader.biHeight = rows;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 24;
        bi.bmiHeader.biCompression = BI_RGB;
        const int done = StretchDIBits(dc, left, top, right - left, bottom - top, 0, 0, im->w, rows, buf, &bi,
                                       DIB_RGB_COLORS, SRCCOPY);
        ok = done != 0 && done != (int)GDI_ERROR;
    }
    SDL_free(buf);
    return ok;
}

static print_result system_error(char *note, size_t cap, DWORD code) {
    wchar_t wide[300] = L"";
    char text[600] = "";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, wide, 300, NULL);
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, sizeof text, NULL, NULL);
    if (code && text[0])
        SDL_snprintf(note, cap, "The printer did not accept the page: %s", text);
    else
        SDL_strlcpy(note, "The printer did not accept the page.", cap);
    return PRINT_FAILED;
}

static print_result print_page(HDC dc, print_job *job, char *note, size_t cap) {
    const double kx = GetDeviceCaps(dc, LOGPIXELSX) / 25.4, ky = GetDeviceCaps(dc, LOGPIXELSY) / 25.4;
    const int ox = GetDeviceCaps(dc, PHYSICALOFFSETX), oy = GetDeviceCaps(dc, PHYSICALOFFSETY);
    const int rw = GetDeviceCaps(dc, HORZRES), rh = GetDeviceCaps(dc, VERTRES);
    int pw = GetDeviceCaps(dc, PHYSICALWIDTH), ph = GetDeviceCaps(dc, PHYSICALHEIGHT);
    if (kx <= 0 || ky <= 0 || rw <= 0 || rh <= 0) return system_error(note, cap, 0);
    if (pw < rw) pw = rw; /* some drivers leave these out */
    if (ph < rh) ph = rh;
    const ie_print_page page = { pw / kx, ph / ky, ox / kx, oy / ky, (ox + rw) / kx, (oy + rh) / ky };
    const ie_print_place at = ie_print_layout(&page, job->im.w, job->im.h, job->dpi, &job->setup);
    ie_image im;
    SDL_zero(im);
    if (!at.sw || !page_picture(job, &at, SDL_min(kx, ky) * 25.4, &im)) {
        SDL_strlcpy(note, "There is not enough memory to print this image.", cap);
        return PRINT_FAILED;
    }

    wchar_t title[200];
    if (!MultiByteToWideChar(CP_UTF8, 0, job->title, -1, title, 200)) lstrcpyW(title, L"Image");
    DOCINFOW doc;
    SDL_zero(doc);
    doc.cbSize = sizeof doc;
    doc.lpszDocName = title;
    print_result res = PRINT_SENT;
    SetLastError(0);
    if (StartDocW(dc, &doc) <= 0) { /* printing to a file asks for its name here */
        const DWORD code = GetLastError();
        res = code == ERROR_CANCELLED || code == ERROR_PRINT_CANCELLED ? PRINT_CANCELLED
                                                                       : system_error(note, cap, code);
    } else if (StartPage(dc) <= 0 || !draw(dc, &im, at.px * kx - ox, at.py * ky - oy, at.pw * kx, at.ph * ky) ||
               EndPage(dc) <= 0) {
        const DWORD code = GetLastError();
        AbortDoc(dc);
        res = code == ERROR_CANCELLED || code == ERROR_PRINT_CANCELLED ? PRINT_CANCELLED
                                                                       : system_error(note, cap, code);
    } else if (EndDoc(dc) <= 0)
        res = system_error(note, cap, GetLastError());
    ie_image_free(&im);
    return res;
}

print_result print_run(SDL_Window *win, print_job *job, char *note, size_t cap) {
    PRINTDLGW d;
    SDL_zero(d);
    note[0] = 0;
    d.lStructSize = sizeof d;
    d.Flags = PD_RETURNDEFAULT;
    if (PrintDlgW(&d) && d.hDevMode) choose_paper(d.hDevMode, d.hDevNames, job);
    d.hwndOwner = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    d.Flags = PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE | PD_NOPAGENUMS | PD_NOSELECTION | PD_HIDEPRINTTOFILE;
    d.nCopies = 1;
    print_result res = PRINT_CANCELLED;
    if (PrintDlgW(&d)) {
        if (d.hDevNames) {
            const DEVNAMES *n = (const DEVNAMES *)GlobalLock(d.hDevNames);
            if (n)
                WideCharToMultiByte(CP_UTF8, 0, (const wchar_t *)n + n->wDeviceOffset, -1, note, (int)cap, NULL, NULL);
            GlobalUnlock(d.hDevNames);
        }
        res = d.hDC ? print_page(d.hDC, job, note, cap) : system_error(note, cap, 0);
    } else {
        const DWORD code = CommDlgExtendedError();
        if (code == PDERR_NODEFAULTPRN || code == PDERR_NODEVICES)
            SDL_strlcpy(note, "No printer is set up in Windows.", cap);
        else if (code)
            SDL_snprintf(note, cap, "Windows could not show the print dialog (error %lu).", (unsigned long)code);
        if (code) res = PRINT_FAILED;
    }
    if (d.hDC) DeleteDC(d.hDC);
    if (d.hDevMode) GlobalFree(d.hDevMode);
    if (d.hDevNames) GlobalFree(d.hDevNames);
    ie_image_free(&job->im);
    return res;
}

#else
/* ---- Linux and macOS: CUPS ---- */

bool print_has_dialog(void) { return false; }

/* What the command printed, SDL_free'd, or NULL when it could not run. */
static char *run(const char *const *args, int *code) {
    SDL_Environment *env = SDL_CreateEnvironment(true);
    if (env) SDL_SetEnvironmentVariable(env, "LC_ALL", "C", true);
    const SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(p, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process *proc = SDL_CreateProcessWithProperties(p);
    char *out = proc ? (char *)SDL_ReadProcess(proc, NULL, code) : NULL;
    SDL_DestroyProcess(proc);
    SDL_DestroyProperties(p);
    SDL_DestroyEnvironment(env);
    return out;
}

static size_t line_length(const char *s) {
    size_t n = 0;
    while (s[n] && s[n] != '\r' && s[n] != '\n') n++;
    return n;
}

int print_list(char *names, size_t cap, int *first) {
    static const char *const ALL[] = { "lpstat", "-e", NULL }, *const DEFAULT[] = { "lpstat", "-d", NULL };
    int code = 0, n = 0;
    size_t used = 0;
    *first = 0;
    char *list = run(ALL, &code);
    if (!list || code) {
        SDL_free(list);
        return 0;
    }
    char *def = run(DEFAULT, &code), *name = def ? SDL_strstr(def, ": ") : NULL;
    if (name) {
        name += 2;
        name[line_length(name)] = 0;
    }
    for (char *s = list; *s;) {
        const size_t len = line_length(s);
        const char *next = s + len + (s[len] ? 1 : 0);
        s[len] = 0;
        if (len && used + len + 1 <= cap) {
            SDL_memcpy(names + used, s, len + 1);
            used += len + 1;
            if (name && !SDL_strcmp(name, s)) *first = n;
            n++;
        }
        s = (char *)next;
    }
    SDL_free(def);
    SDL_free(list);
    return n;
}

/* The names from PWG 5101.1, which CUPS knows. */
static void media_name(const ie_paper *p, char *out, size_t cap) {
    static const char *const NAMES[][2] = {
        { "Letter", "na_letter_8.5x11in" },   { "Legal", "na_legal_8.5x14in" },
        { "Tabloid", "na_ledger_11x17in" },   { "Photo 4 x 6 in", "na_index-4x6_4x6in" },
        { "Photo 5 x 7 in", "na_5x7_5x7in" }, { "Photo 8 x 10 in", "na_govt-letter_8x10in" }
    };
    SDL_snprintf(out, cap, "iso_%c%c_%dx%dmm", SDL_tolower(p->name[0]), p->name[1], (int)p->w, (int)p->h);
    for (size_t i = 0; i < SDL_arraysize(NAMES); i++)
        if (!SDL_strcmp(NAMES[i][0], p->name)) SDL_strlcpy(out, NAMES[i][1], cap);
}

print_result print_run(SDL_Window *win, print_job *job, char *note, size_t cap) {
    (void)win;
    const ie_paper *p = ie_paper_at(job->paper);
    const double w = job->landscape ? p->h : p->w, h = job->landscape ? p->w : p->h;
    const ie_print_page page = { w, h, 0, 0, w, h }; /* the printer's own edges are not known here */
    const ie_print_place at = ie_print_layout(&page, job->im.w, job->im.h, job->dpi, &job->setup);
    ie_image im;
    SDL_zero(im);
    if (!at.sw || !page_picture(job, &at, 0, &im)) {
        SDL_strlcpy(note, "There is not enough memory to print this image.", cap);
        return PRINT_FAILED;
    }
    for (size_t i = 0, n = (size_t)im.w * (size_t)im.h; i < n; i++) SDL_memmove(im.px + i * 3, im.px + i * 4, 3);
    ie_buf pdf;
    SDL_zero(pdf);
    const bool made = ie_print_pdf(&page, &at, im.px, im.w, im.h, !job->hard, job->title, &pdf);
    ie_image_free(&im);

    /* Only this user may read the file; lp copies it before it returns. */
    char path[1100];
    const char *dir = SDL_getenv("TMPDIR");
    SDL_snprintf(path, sizeof path, "%s/whiteroom-XXXXXX", dir && dir[0] ? dir : "/tmp");
    const int fd = made ? mkstemp(path) : -1;
    bool ok = fd >= 0;
    for (size_t done = 0; ok && done < pdf.len;) {
        const ssize_t k = write(fd, pdf.data + done, pdf.len - done);
        if (k > 0)
            done += (size_t)k;
        else
            ok = false;
    }
    if (fd >= 0) ok = close(fd) == 0 && ok;
    ie_buf_free(&pdf);
    print_result res = PRINT_FAILED;
    if (ok) {
        char copies[16], media[80];
        SDL_snprintf(copies, sizeof copies, "%d", job->copies);
        SDL_strlcpy(media, "media=", sizeof media);
        media_name(p, media + 6, sizeof media - 6);
        const char *const args[] = { "lp",  "-d", job->printer,         "-n", copies, "-t", job->title, "-o",
                                     media, "-o", "print-scaling=none", "--", path,   NULL };
        int code = 0;
        char *said = run(args, &code);
        if (said && code == 0) {
            res = PRINT_SENT;
            SDL_strlcpy(note, job->printer, cap);
        } else if (said)
            SDL_snprintf(note, cap, "The printer did not accept the page: %s", said);
        else
            SDL_snprintf(note, cap, "The printing command could not be started: %s", SDL_GetError());
        SDL_free(said);
    } else
        SDL_strlcpy(note,
                    made ? "The page could not be written to a temporary file."
                         : "There is not enough memory to print this image.",
                    cap);
    if (fd >= 0) unlink(path);
    return res;
}
#endif
