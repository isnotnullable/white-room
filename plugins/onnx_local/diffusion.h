/* SPDX-License-Identifier: MIT */
/* The parts of image from text that are not a network: how a description
 * becomes numbers, and how noise becomes a picture in a number of steps. */
#ifndef IE_DIFFUSION_H
#define IE_DIFFUSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum { DF_TOKENS = 77, DF_START = 49406, DF_END = 49407, DF_MAX_STEPS = 100 };

typedef struct df_words df_words;

/* vocab: the JSON table of CLIP's tokenizer; merges: its list of merges. Both
 * are whole files in memory. NULL when they cannot be read. */
df_words *df_words_new(const char *vocab, size_t vocab_len, const char *merges, size_t merges_len);
void df_words_free(df_words *w);
/* The description as the text encoders take it: a start mark, the words, an
 * end mark, and `pad` up to the end. What does not fit is left out. */
void df_tokens(const df_words *w, const char *text, int64_t pad, int64_t out[DF_TOKENS]);

/* The size to make for a picture of w x h: the one of the model's trained
 * sizes with the closest proportions. */
void df_size(int w, int h, int *mw, int *mh);

/* The steps of an Euler sampler with SDXL's noise schedule: the time given to
 * the network at each step, and the amount of noise before it, with 0 after
 * the last one. */
void df_schedule(int steps, float *time, float *sigma);
/* Standard normal numbers that depend only on the seed. */
void df_noise(uint64_t seed, float *out, size_t n);

#endif
