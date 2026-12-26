/* SPDX-License-Identifier: MIT */
/* Shared by record.c and action.c. */
#ifndef IE_ACTION_INTERNAL_H
#define IE_ACTION_INTERNAL_H

#include "doc_internal.h"
#include "ie/ie_action.h"

typedef struct action_step {
    char *op;    /* NULL: a change that cannot be made again */
    char *title; /* for people */
    ie_buf args; /* lines of "key = value" */
    int after;   /* recording: the active layer after it */
} action_step;

struct ie_action {
    action_step *steps;
    int count, cap;
};

action_step *action_add(ie_action *a, const char *title); /* NULL: full, or no memory */
void action_step_clear(action_step *s);
char *action_copy(const char *s);
void action_put(ie_buf *b, const char *key, const char *fmt, ...);
/* Where a transform of the active layer counts from: the middle of what it
 * would move. False on an infinite canvas or when there is nothing. */
bool action_middle(const ie_doc *d, double *x, double *y);

/* The words that files use. */
const char *action_blend_word(int blend);
const char *action_adjust_word(int type);
const char *action_profile_word(int id);

#endif
