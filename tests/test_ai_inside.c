/* SPDX-License-Identifier: MIT */
/* Phone builds run the model host on a thread of the app. */
#include "ai_jobs.h"

#include <stdio.h>
#include <string.h>

#include "ie/ie_plugin_api.h"

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                   \
        }                                                                                                              \
    } while (0)

static ai_job *upscale(int side) {
    char json[400];
    const size_t n = (size_t)side * (size_t)side * 4;
    uint8_t *px = (uint8_t *)SDL_malloc(n);
    for (size_t i = 0; i < n; i++) px[i] = i % 4 == 3 ? 255 : (uint8_t)(i / 64);
    SDL_snprintf(json, sizeof json,
                 "{\"plugin\":\"static:ie_builtin\",\"settings\":{},\"model\":\"classic-upscale\",\"task\":%d,"
                 "\"w\":%d,\"h\":%d,\"scale\":2,\"seed\":1,\"prompt\":\"\",\"params\":{}}",
                 (int)IE_TASK_UPSCALE, side, side);
    return ai_job_run(json, px, n, NULL, 0, SDL_EVENT_USER);
}

static ai_state wait_for(ai_job *j, ai_state least) {
    for (int i = 0; i < 2000 && ai_job_state(j) < least; i++) SDL_Delay(5);
    return ai_job_state(j);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    CHECK(SDL_Init(SDL_INIT_EVENTS));
    ai_job *j = ai_job_list("{\"plugin\":\"static:ie_builtin\",\"settings\":{}}", SDL_EVENT_USER);
    CHECK(wait_for(j, AI_DONE) == AI_DONE && strstr(ai_job_text(j), "classic-upscale"));
    ai_job_free(j);
    j = ai_job_list("{\"plugin\":\"static:ie_nothing\",\"settings\":{}}", SDL_EVENT_USER);
    CHECK(wait_for(j, AI_DONE) == AI_FAILED);
    ai_job_free(j);

    for (int round = 0; round < 3; round++) {
        /* Stopped before it was accepted, and right after. The next still works. */
        j = upscale(600);
        if (round) CHECK(wait_for(j, AI_ASKING) == AI_ASKING);
        if (round == 2) ai_job_accept(j);
        ai_job_free(j);
        j = upscale(300);
        CHECK(wait_for(j, AI_ASKING) == AI_ASKING && ai_job_plan(j)->calls == 1);
        ai_job_accept(j);
        CHECK(wait_for(j, AI_DONE) == AI_DONE);
        const ai_output *out = NULL;
        CHECK(ai_job_outputs(j, &out) == 1 && out[0].image.w == 600 && out[0].image.h == 600);
        ai_job_free(j);
    }
    SDL_Quit();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
