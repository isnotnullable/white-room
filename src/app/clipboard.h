/* SPDX-License-Identifier: MIT */
/* Copied pixels, inside the program and shared with other programs.
 *
 * Copying keeps the pixels here and tells the system that there is a picture.
 * It is only encoded once another program asks for it. Pasting takes whatever
 * was copied last, here or elsewhere. */
#ifndef APP_CLIPBOARD_H
#define APP_CLIPBOARD_H
#include "ie/ie_doc.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct clip_image {
    void    *px;                /* straight alpha */
    ie_format fmt;              /* IE_FMT_RGBA8 or IE_FMT_RGBA16; other programs get 8 bits */
    int      x, y, w, h;        /* where in its document it was */
    bool     keep_here;         /* that document must not leave this computer */
} clip_image;

/* Takes over px, which was malloc'd. `keep_here`: ask the system not to send
 * it to other computers. Returns false when other programs should have got it
 * but cannot; pasting in this program works all the same. */
bool              clipboard_put(void *px, ie_format fmt, int x, int y, int w, int h, bool keep_here);
/* What was copied in this program, or NULL. */
const clip_image *clipboard_image(void);

typedef enum clip_result { CLIP_NOTHING, CLIP_PASTED, CLIP_FAILED } clip_result;
/* Add what another program copied as a layer: a picture, or image files.
 * CLIP_NOTHING: there is none, or this program copied something later. `note`
 * gets the reason for a failure, or a remark, or nothing. */
clip_result       clipboard_import(ie_doc *d, char *note, size_t cap);
/* The same as a new image. What this program copied counts too. *made is that
 * image, or NULL when files were copied: `file` gets the path of each. */
clip_result       clipboard_open(ie_doc **made, void (*file)(void *user, const char *path), void *user, char *note, size_t cap);
/* Would pasting do something? Cheap enough for every frame. */
bool              clipboard_any(void);

/* The setting that other programs may take part. On at first. Turning it off
 * takes back what they could still get. */
void              clipboard_share(bool on);
bool              clipboard_shared(void);

void              clipboard_quit(void);
#ifdef __cplusplus
}
#endif
#endif
