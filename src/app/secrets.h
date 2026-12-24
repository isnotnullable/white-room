/* SPDX-License-Identifier: MIT */
#ifndef APP_SECRETS_H
#define APP_SECRETS_H
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* API keys in the operating system's credential store: Credential Manager on
 * Windows, Keychain on macOS, the Secret Service on Linux (through the
 * secret-tool program). Never in a file of ours. */
bool secret_save(const char *name, const char *value);
bool secret_load(const char *name, char *out, size_t cap);
void secret_delete(const char *name);

#ifdef __cplusplus
}
#endif
#endif
