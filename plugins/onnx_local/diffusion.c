/* SPDX-License-Identifier: MIT */
/* Sources: "Neural Machine Translation of Rare Words with Subword Units"
 * (Sennrich et al., 2016), CLIP's byte pair tokenizer as in the transformers
 * library (Apache-2.0), "Elucidating the Design Space of Diffusion-Based
 * Generative Models" (Karras et al., 2022), and the Euler scheduler of the
 * diffusers library (Apache-2.0). */
#include "diffusion.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson/yyjson.h"

/* ---- words ---- */

typedef struct entry {
    const char *key;
    int value;
} entry;

struct df_words {
    yyjson_doc *vocab_doc;
    char *merge_text;
    entry *vocab, *merges; /* sorted by key; a merge's key is "left right" */
    size_t vocab_n, merge_n;
};

static int by_key(const void *a, const void *b) { return strcmp(((const entry *)a)->key, ((const entry *)b)->key); }

static int look_up(const entry *list, size_t n, const char *key) {
    const entry want = { key, 0 };
    const entry *e = (const entry *)bsearch(&want, list, n, sizeof *list, by_key);
    return e ? e->value : -1;
}

void df_words_free(df_words *w) {
    if (!w) return;
    yyjson_doc_free(w->vocab_doc);
    free(w->merge_text);
    free(w->vocab);
    free(w->merges);
    free(w);
}

df_words *df_words_new(const char *vocab, size_t vocab_len, const char *merges, size_t merges_len) {
    df_words *w = (df_words *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->vocab_doc = yyjson_read(vocab, vocab_len, 0);
    yyjson_val *root = yyjson_doc_get_root(w->vocab_doc), *key;
    w->vocab = yyjson_is_obj(root) ? (entry *)malloc((yyjson_obj_size(root) + 1) * sizeof(entry)) : NULL;
    w->merge_text = (char *)malloc(merges_len + 1);
    size_t lines = 1;
    for (size_t i = 0; i < merges_len; i++) lines += merges[i] == '\n';
    w->merges = (entry *)malloc(lines * sizeof(entry));
    if (!w->vocab || !w->merge_text || !w->merges) {
        df_words_free(w);
        return NULL;
    }
    size_t i, max;
    yyjson_val *val;
    yyjson_obj_foreach(root, i, max, key, val) {
        w->vocab[w->vocab_n].key = yyjson_get_str(key);
        w->vocab[w->vocab_n++].value = yyjson_get_int(val);
    }
    memcpy(w->merge_text, merges, merges_len);
    w->merge_text[merges_len] = 0;
    int rank = 0;
    for (char *line = w->merge_text, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        line[strcspn(line, "\r")] = 0;
        if (strncmp(line, "#version", 8) == 0 || !strchr(line, ' ')) continue;
        w->merges[w->merge_n].key = line;
        w->merges[w->merge_n++].value = rank++;
    }
    qsort(w->vocab, w->vocab_n, sizeof(entry), by_key);
    qsort(w->merges, w->merge_n, sizeof(entry), by_key);
    return w;
}

/* One character of UTF-8; what is not valid counts as one byte. */
static int decode(const unsigned char *s, uint32_t *c) {
    const int n = s[0] < 0x80             ? 1
                  : (s[0] & 0xE0) == 0xC0 ? 2
                  : (s[0] & 0xF0) == 0xE0 ? 3
                  : (s[0] & 0xF8) == 0xF0 ? 4
                                          : 0;
    *c = n > 1 ? s[0] & (0x7Fu >> n) : s[0];
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *c = s[0];
            return 1;
        }
        *c = *c << 6 | (s[i] & 0x3Fu);
    }
    return n ? n : 1;
}

static int encode(uint32_t c, char *out) {
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    const int n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    for (int i = n - 1; i > 0; i--, c >>= 6) out[i] = (char)(0x80 | (c & 0x3F));
    out[0] = (char)((0xF00u >> n) | c);
    return n;
}

/* The alphabets that have capitals and are likely in a description. */
static uint32_t lower(uint32_t c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) return c + 32;
    if ((c >= 0x391 && c <= 0x3AB && c != 0x3A2) || (c >= 0x410 && c <= 0x42F)) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    if (c >= 0x100 && c <= 0x177 && !(c & 1)) return c + 1;
    return c;
}

enum kind { SPACE, LETTER, DIGIT, OTHER };

static enum kind kind_of(uint32_t c) {
    if (c == ' ' || (c >= '\t' && c <= '\r') || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200A)) return SPACE;
    if (c >= '0' && c <= '9') return DIGIT;
    if (c < 0x80) return c >= 'a' && c <= 'z' ? LETTER : OTHER;
    /* Signs and punctuation; everything else is taken to be a letter. */
    if ((c < 0xC0 && c != 0xAA && c != 0xB5 && c != 0xBA) || c == 0xD7 || c == 0xF7 || (c >= 0x2010 && c <= 0x2BFF) ||
        (c >= 0x3001 && c <= 0x303F) || (c >= 0xFF01 && c <= 0xFF0F) || c >= 0x1F000)
        return OTHER;
    return LETTER;
}

/* The tokenizer works on bytes, each written as a printable character. */
static int byte_char(unsigned char b, char *out) {
    if ((b >= 33 && b <= 126) || (b >= 161 && b != 173)) return encode(b, out);
    const uint32_t n = b < 33 ? b : b == 173 ? 66u : (uint32_t)b - 127 + 33;
    return encode(256 + n, out);
}

enum { MAX_PIECES = 128, PIECE = 256 };

/* One word: split into bytes, then join the pairs that the list names, the
 * earliest in the list first. */
static void word(const df_words *w, const char *s, size_t len, int64_t *out, int *count) {
    char piece[MAX_PIECES][PIECE];
    int n = 0;
    for (size_t i = 0; i < len && n < MAX_PIECES; i++, n++) piece[n][byte_char((unsigned char)s[i], piece[n])] = 0;
    if (!n) return;
    memcpy(piece[n - 1] + strlen(piece[n - 1]), "</w>", 5);
    for (;;) {
        int best = -1, at = 0;
        char pair[2 * PIECE];
        for (int i = 0; i + 1 < n; i++) {
            snprintf(pair, sizeof pair, "%.255s %.255s", piece[i], piece[i + 1]);
            const int rank = look_up(w->merges, w->merge_n, pair);
            if (rank >= 0 && (best < 0 || rank < best)) {
                best = rank;
                at = i;
            }
        }
        if (best < 0) break;
        const size_t left = strlen(piece[at]), right = strlen(piece[at + 1]);
        if (left + right >= PIECE) break;
        memcpy(piece[at] + left, piece[at + 1], right + 1);
        memmove(piece[at + 1], piece[at + 2], (size_t)(n - at - 2) * PIECE);
        n--;
    }
    for (int i = 0; i < n && *count < DF_TOKENS - 1; i++) {
        const int id = look_up(w->vocab, w->vocab_n, piece[i]);
        if (id >= 0) out[(*count)++] = id;
    }
}

void df_tokens(const df_words *w, const char *text, int64_t pad, int64_t out[DF_TOKENS]) {
    static const char *const ENDINGS[] = { "'s", "'t", "'re", "'ve", "'m", "'ll", "'d" };
    char clean[4096];
    size_t len = 0;
    for (const unsigned char *s = (const unsigned char *)text; *s && len + 4 < sizeof clean;) {
        uint32_t c;
        s += decode(s, &c);
        if (c == 0x2019) c = '\''; /* a typed apostrophe */
        len += (size_t)encode(lower(c), clean + len);
    }
    clean[len] = 0;

    int count = 1;
    out[0] = DF_START;
    for (size_t i = 0; i < len && count < DF_TOKENS - 1;) {
        uint32_t c;
        size_t end = i + (size_t)decode((const unsigned char *)clean + i, &c);
        const enum kind k = kind_of(c);
        if (k == SPACE) {
            i = end;
            continue;
        }
        size_t ending = 0;
        for (size_t e = 0; !ending && e < sizeof ENDINGS / sizeof ENDINGS[0]; e++)
            if (strncmp(clean + i, ENDINGS[e], strlen(ENDINGS[e])) == 0) ending = strlen(ENDINGS[e]);
        if (ending)
            end = i + ending;
        else if (k != DIGIT) /* a run of letters, or of signs */
            while (end < len) {
                uint32_t d;
                const int step = decode((const unsigned char *)clean + end, &d);
                if (kind_of(d) != k) break;
                end += (size_t)step;
            }
        word(w, clean + i, end - i, out, &count);
        i = end;
    }
    out[count++] = DF_END;
    while (count < DF_TOKENS) out[count++] = pad;
}

/* ---- the picture ---- */

void df_size(int w, int h, int *mw, int *mh) {
    static const int SIZES[][2] = { { 1024, 1024 }, { 1152, 896 }, { 1216, 832 }, { 1344, 768 }, { 1536, 640 } };
    const bool tall = h > w;
    const double want = log(tall ? (double)h / (w > 0 ? w : 1) : (double)w / (h > 0 ? h : 1));
    int best = 0;
    for (int i = 1; i < (int)(sizeof SIZES / sizeof SIZES[0]); i++)
        if (fabs(log((double)SIZES[i][0] / SIZES[i][1]) - want) <
            fabs(log((double)SIZES[best][0] / SIZES[best][1]) - want))
            best = i;
    *mw = SIZES[best][tall ? 1 : 0];
    *mh = SIZES[best][tall ? 0 : 1];
}

void df_schedule(int steps, float *time, float *sigma) {
    enum { TRAINED = 1000 };
    double noise[TRAINED], keep = 1.0;
    const double a = sqrt(0.00085), b = sqrt(0.012);
    for (int i = 0; i < TRAINED; i++) {
        const double r = a + (b - a) * i / (TRAINED - 1);
        keep *= 1.0 - r * r;
        noise[i] = sqrt((1.0 - keep) / keep);
    }
    for (int i = 0; i < steps; i++) {
        const int t = (steps - 1 - i) * (TRAINED / steps) + 1;
        time[i] = (float)t;
        sigma[i] = (float)noise[t];
    }
    sigma[steps] = 0.0f;
}

static uint64_t next(uint64_t *state) { /* splitmix64 */
    uint64_t z = (*state += 0x9E3779B97F4A7C15u);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
    return z ^ (z >> 31);
}

void df_noise(uint64_t seed, float *out, size_t n) {
    for (size_t i = 0; i < n; i += 2) { /* Box and Muller */
        const double u = ((double)(next(&seed) >> 11) + 1.0) / 9007199254740993.0;
        const double v = (double)(next(&seed) >> 11) / 9007199254740992.0;
        const double r = sqrt(-2.0 * log(u)), a = 6.283185307179586 * v;
        out[i] = (float)(r * cos(a));
        if (i + 1 < n) out[i + 1] = (float)(r * sin(a));
    }
}
