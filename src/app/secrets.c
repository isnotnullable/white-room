/* SPDX-License-Identifier: MIT */
/* Sources: Windows Credentials Management API, Apple Keychain Services and
 * the secret-tool manual page. */
#include "secrets.h"

#include <SDL3/SDL.h>

#define SERVICE     "White Room"
#define OLD_SERVICE "img_edit_modern" /* the app's first name; keys saved then still load */

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <wincred.h>

static bool target(const char *service, const char *name, wchar_t *out, int cap) {
    char full[512];
    SDL_snprintf(full, sizeof full, "%s/%s", service, name);
    return MultiByteToWideChar(CP_UTF8, 0, full, -1, out, cap) > 0;
}

static bool save(const char *service, const char *name, const char *value) {
    wchar_t t[512];
    CREDENTIALW c;
    if (!target(service, name, t, 512)) return false;
    SDL_zero(c);
    c.Type = CRED_TYPE_GENERIC;
    c.TargetName = t;
    c.UserName = (LPWSTR)L"api key";
    c.CredentialBlob = (LPBYTE)(uintptr_t)value;
    c.CredentialBlobSize = (DWORD)SDL_strlen(value);
    c.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&c, 0);
}

static bool load(const char *service, const char *name, char *out, size_t cap) {
    wchar_t t[512];
    PCREDENTIALW c = NULL;
    if (!target(service, name, t, 512) || !CredReadW(t, CRED_TYPE_GENERIC, 0, &c)) return false;
    const bool ok = c->CredentialBlobSize > 0 && c->CredentialBlobSize < cap;
    if (ok) {
        SDL_memcpy(out, c->CredentialBlob, c->CredentialBlobSize);
        out[c->CredentialBlobSize] = 0;
    }
    CredFree(c);
    return ok;
}

static void drop(const char *service, const char *name) {
    wchar_t t[512];
    if (target(service, name, t, 512)) CredDeleteW(t, CRED_TYPE_GENERIC, 0);
}

#elif defined(__ANDROID__)
#  include "mobile.h"

/* The phone version never went by the old name. */
static bool save(const char *service, const char *name, const char *value) {
    (void)service;
    return mobile_secret_save(name, value);
}
static bool load(const char *service, const char *name, char *out, size_t cap) {
    return service[0] == SERVICE[0] && mobile_secret_load(name, out, cap);
}
static void drop(const char *service, const char *name) {
    if (service[0] == SERVICE[0]) mobile_secret_save(name, NULL);
}

#elif defined(__APPLE__)
#  include <CoreFoundation/CoreFoundation.h>
#  include <Security/Security.h>

static CFMutableDictionaryRef query(const char *service, const char *name) {
    CFMutableDictionaryRef q = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    CFStringRef account = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
    CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
    CFStringRef from = CFStringCreateWithCString(NULL, service, kCFStringEncodingUTF8);
    if (from) {
        CFDictionarySetValue(q, kSecAttrService, from);
        CFRelease(from);
    }
    if (account) {
        CFDictionarySetValue(q, kSecAttrAccount, account);
        CFRelease(account);
    }
    return q;
}

static void drop(const char *service, const char *name);

static bool save(const char *service, const char *name, const char *value) {
    drop(service, name);
    CFMutableDictionaryRef q = query(service, name);
    CFDataRef data = CFDataCreate(NULL, (const UInt8 *)value, (CFIndex)SDL_strlen(value));
    CFDictionarySetValue(q, kSecValueData, data);
    const OSStatus st = SecItemAdd(q, NULL);
    CFRelease(data);
    CFRelease(q);
    return st == errSecSuccess;
}

static bool load(const char *service, const char *name, char *out, size_t cap) {
    CFMutableDictionaryRef q = query(service, name);
    CFTypeRef found = NULL;
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(q, kSecMatchLimit, kSecMatchLimitOne);
    bool ok = SecItemCopyMatching(q, &found) == errSecSuccess && found;
    CFRelease(q);
    if (!ok) return false;
    const CFIndex n = CFDataGetLength((CFDataRef)found);
    ok = n > 0 && (size_t)n < cap;
    if (ok) {
        SDL_memcpy(out, CFDataGetBytePtr((CFDataRef)found), (size_t)n);
        out[n] = 0;
    }
    CFRelease(found);
    return ok;
}

static void drop(const char *service, const char *name) {
    CFMutableDictionaryRef q = query(service, name);
    SecItemDelete(q);
    CFRelease(q);
}

#else

/* The value goes through a pipe, so it never shows up in the process list. */
static bool tool(const char *const *args, const char *input, char *out, size_t cap) {
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)(uintptr_t)args);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_Process *p = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!p) return false;
    SDL_IOStream *in = SDL_GetProcessInput(p);
    bool ok = !input || SDL_WriteIO(in, input, SDL_strlen(input)) == SDL_strlen(input);
    SDL_CloseIO(in);
    size_t n = 0;
    int code = -1;
    char *text = (char *)SDL_ReadProcess(p, &n, &code);
    ok = ok && code == 0;
    if (ok && out) {
        while (n > 0 && text && text[n - 1] == '\n') n--;
        ok = text && n > 0 && n < cap;
        if (ok) {
            SDL_memcpy(out, text, n);
            out[n] = 0;
        }
    }
    if (text) SDL_memset(text, 0, n);
    SDL_free(text);
    SDL_DestroyProcess(p);
    return ok;
}

static bool save(const char *service, const char *name, const char *value) {
    const char *args[] = {
        "secret-tool", "store", "--label=White Room API key", "service", service, "name", name, NULL
    };
    return tool(args, value, NULL, 0);
}

static bool load(const char *service, const char *name, char *out, size_t cap) {
    const char *args[] = { "secret-tool", "lookup", "service", service, "name", name, NULL };
    return tool(args, NULL, out, cap);
}

static void drop(const char *service, const char *name) {
    const char *args[] = { "secret-tool", "clear", "service", service, "name", name, NULL };
    tool(args, NULL, NULL, 0);
}
#endif

bool secret_save(const char *name, const char *value) {
    if (!save(SERVICE, name, value)) return false;
    drop(OLD_SERVICE, name);
    return true;
}

bool secret_load(const char *name, char *out, size_t cap) {
    return load(SERVICE, name, out, cap) || load(OLD_SERVICE, name, out, cap);
}

void secret_delete(const char *name) {
    drop(SERVICE, name);
    drop(OLD_SERVICE, name);
}
