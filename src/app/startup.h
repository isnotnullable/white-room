/* SPDX-License-Identifier: MIT */
/* How long the program took to start, step by step. Shown in Help > About.
 * With --startup-time FILE the program writes it to FILE and ends. */
#ifndef STARTUP_H
#define STARTUP_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* A step has ended. Steps after startup_done are listed, but do not count. */
void startup_step(const char *name);
/* The program can be used. */
void startup_done(void);
/* Milliseconds from the start of the process to startup_done, 0 before that. */
double startup_total(void);
/* One line for each step, with the total where startup_done was called. */
const char *startup_report(void);

#ifdef __cplusplus
}
#endif
#endif
