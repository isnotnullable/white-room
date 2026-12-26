/* SPDX-License-Identifier: MIT */
/* iPhone and iPad. Sources: Apple's UIKit and Foundation reference. */
#include "mobile.h"

#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "ie/ie_http.h"

/* ---- network: a blocking call on top of NSURLSession ---- */

@interface HttpCall : NSObject <NSURLSessionDataDelegate>
@property(nonatomic) NSCondition *lock;
@property(nonatomic) NSMutableArray<NSData *> *parts; /* arrived, not yet taken */
@property(nonatomic) NSUInteger waiting;              /* bytes in there */
@property(nonatomic) NSInteger status;
@property(nonatomic) BOOL done, follow, stopped;
@property(nonatomic) NSError *error;
@property(nonatomic) NSURLSessionDataTask *task;
@end

@implementation HttpCall

- (instancetype)init {
    if ((self = [super init])) {
        _lock = [NSCondition new];
        _parts = [NSMutableArray new];
    }
    return self;
}

- (void)URLSession:(NSURLSession *)session
              dataTask:(NSURLSessionDataTask *)task
    didReceiveResponse:(NSURLResponse *)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))go {
    [self.lock lock];
    self.status = ((NSHTTPURLResponse *)response).statusCode;
    [self.lock unlock];
    go(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession *)session dataTask:(NSURLSessionDataTask *)task didReceiveData:(NSData *)data {
    [self.lock lock];
    /* Do not let a fast network fill the memory while the disk is slow. */
    while (self.waiting > 8u << 20 && !self.stopped) [self.lock wait];
    [self.parts addObject:data];
    self.waiting += data.length;
    [self.lock broadcast];
    [self.lock unlock];
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task didCompleteWithError:(NSError *)error {
    [self.lock lock];
    self.error = error;
    self.done = YES;
    [self.lock broadcast];
    [self.lock unlock];
}

- (void)URLSession:(NSURLSession *)session
                          task:(NSURLSessionTask *)task
    willPerformHTTPRedirection:(NSHTTPURLResponse *)response
                    newRequest:(NSURLRequest *)request
             completionHandler:(void (^)(NSURLRequest *))go {
    const BOOL safe = [request.URL.scheme.lowercaseString isEqualToString:@"https"];
    go(self.follow && safe ? request : nil);
}

- (void)stop {
    [self.lock lock];
    self.stopped = YES;
    [self.lock broadcast];
    [self.lock unlock];
    [self.task cancel];
}

@end

static HttpCall *g_current; /* the model request that http_stop cuts off */

static bool http_send(const ie_http_request *r, int *status, bool (*take)(const void *, size_t, void *), void *user,
                      char *err, size_t errlen) {
    @autoreleasepool {
        NSURL *url = [NSURL URLWithString:@(r->url)];
        if (!url) {
            SDL_snprintf(err, errlen, "The address is not valid.");
            return false;
        }
        NSMutableURLRequest *q = [NSMutableURLRequest requestWithURL:url
                                                         cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                     timeoutInterval:r->timeout_s > 0 ? r->timeout_s : 600];
        q.HTTPMethod = @(r->method);
        [q setValue:@"WhiteRoom" forHTTPHeaderField:@"User-Agent"];
        for (int i = 0; i < r->header_count; i++) {
            NSString *line = @(r->headers[i]);
            const NSRange colon = [line rangeOfString:@":"];
            if (colon.location == NSNotFound) continue;
            [q setValue:[[line substringFromIndex:colon.location + 1]
                            stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]
                forHTTPHeaderField:[line substringToIndex:colon.location]];
        }
        if (r->body) q.HTTPBody = [NSData dataWithBytes:r->body length:r->body_len];
        HttpCall *c = [HttpCall new];
        c.follow = r->follow;
        NSURLSession *s = [NSURLSession sessionWithConfiguration:NSURLSessionConfiguration.ephemeralSessionConfiguration
                                                        delegate:c
                                                   delegateQueue:nil];
        c.task = [s dataTaskWithRequest:q];
        if (!r->sink) @synchronized(HttpCall.class) {
                g_current = c;
            }
        [c.task resume];
        bool taken = true;
        for (;;) {
            NSData *part = nil;
            [c.lock lock];
            while (!c.parts.count && !c.done) [c.lock wait];
            if (c.parts.count) {
                part = c.parts.firstObject;
                [c.parts removeObjectAtIndex:0];
                c.waiting -= part.length;
                [c.lock broadcast];
            }
            [c.lock unlock];
            if (!part) break;
            if (!take(part.bytes, part.length, user)) {
                taken = false;
                [c stop];
                break;
            }
        }
        @synchronized(HttpCall.class) {
            if (g_current == c) g_current = nil;
        }
        [s invalidateAndCancel];
        *status = (int)c.status;
        if (taken && !c.error && c.status > 0) return true;
        if (!taken)
            SDL_snprintf(err, errlen, "Stopped, or the answer is too large.");
        else if (c.stopped)
            SDL_snprintf(err, errlen, "Stopped.");
        else
            SDL_snprintf(err, errlen, "The connection to %s failed: %s", url.host ? url.host.UTF8String : "the server",
                         c.error ? c.error.localizedDescription.UTF8String : "no answer.");
        return false;
    }
}

static void http_stop(void) {
    HttpCall *c;
    @synchronized(HttpCall.class) {
        c = g_current;
    }
    [c stop];
}

/* ---- files ---- */

static UIViewController *top(SDL_Window *win) {
    UIWindow *w = (__bridge UIWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(win),
                                                              SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, NULL);
    UIViewController *v = w.rootViewController;
    while (v.presentedViewController) v = v.presentedViewController;
    return v;
}

@interface Picker : NSObject <UIDocumentPickerDelegate>
@property(nonatomic) Uint32 event;
@end

@implementation Picker

- (void)answer:(NSString *)path {
    SDL_Event e;
    SDL_zero(e);
    e.type = self.event;
    e.user.data1 = path ? SDL_strdup(path.fileSystemRepresentation) : NULL;
    SDL_PushEvent(&e);
}

- (void)documentPicker:(UIDocumentPickerViewController *)picker didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    [self answer:urls.firstObject.path];
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController *)picker {
    [self answer:nil];
}

@end

static Picker *g_picker; /* the system's view only holds a weak reference */

void mobile_pick(SDL_Window *win, Uint32 event) {
    @autoreleasepool {
        UIDocumentPickerViewController *v = [[UIDocumentPickerViewController alloc]
            initForOpeningContentTypes:@[UTTypeItem]
                                asCopy:YES];
        g_picker = [Picker new];
        g_picker.event = event;
        v.delegate = g_picker;
        [top(win) presentViewController:v animated:YES completion:nil];
    }
}

/* The share sheet: Photos, Files, AirDrop, other apps. */
bool mobile_export(SDL_Window *win, const char *path, const char *mime) {
    (void)mime;
    @autoreleasepool {
        UIViewController *from = top(win);
        if (!from) return false;
        UIActivityViewController *v = [[UIActivityViewController alloc]
            initWithActivityItems:@[[NSURL fileURLWithPath:@(path)]]
            applicationActivities:nil];
        /* An iPad needs a place for it to point at. */
        v.popoverPresentationController.sourceView = from.view;
        v.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(from.view.bounds),
                                                                CGRectGetMidY(from.view.bounds), 1, 1);
        v.popoverPresentationController.permittedArrowDirections = 0;
        [from presentViewController:v animated:YES completion:nil];
        return true;
    }
}

/* ---- the rest ---- */

void mobile_init(void) { ie_http_set_backend(http_send, http_stop); }

const char *mobile_data_dir(void) {
    static char dir[1024];
    if (!dir[0]) SDL_strlcpy(dir, NSBundle.mainBundle.resourcePath.fileSystemRepresentation, sizeof dir);
    return dir;
}

static UIBackgroundTaskIdentifier g_task;
static bool g_has_task;

void mobile_kept(void) {
    if (!g_has_task) return;
    g_has_task = false;
    [UIApplication.sharedApplication endBackgroundTask:g_task];
}

void mobile_keeping(void) {
    if (g_has_task) return;
    g_task = [UIApplication.sharedApplication beginBackgroundTaskWithName:@"Recovery copy"
                                                        expirationHandler:^{ mobile_kept(); }];
    g_has_task = g_task != UIBackgroundTaskInvalid;
}

void mobile_leave(SDL_Window *win) { (void)win; } /* there is no back button */

/* secrets.c uses the keychain here. */
bool mobile_secret_save(const char *name, const char *value) {
    (void)name;
    (void)value;
    return false;
}
bool mobile_secret_load(const char *name, char *out, size_t cap) {
    (void)name;
    (void)out;
    (void)cap;
    return false;
}
