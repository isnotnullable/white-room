/* SPDX-License-Identifier: MIT */
/* Uses White Room on a simulated iPhone, with a picture after each step. */
#import <XCTest/XCTest.h>

@interface Use : XCTestCase
@end

@implementation Use {
    XCUIApplication *app;
    int step;
}

- (void)shot:(NSString *)name after:(NSTimeInterval)seconds {
    [NSThread sleepForTimeInterval:seconds];
    NSString *dir = NSProcessInfo.processInfo.environment[@"PICTURES"];
    NSString *path = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"use-%02d-%@.png", ++step, name]];
    NSData *png = XCUIScreen.mainScreen.screenshot.PNGRepresentation;
    XCTAssert([png writeToFile:path atomically:YES], @"%@", path);
}

/* Points on an iPhone that is 402 points wide. The app draws everything itself,
 * so there are no buttons to look for. */
- (XCUICoordinate *)x:(CGFloat)x y:(CGFloat)y {
    return [[app coordinateWithNormalizedOffset:CGVectorMake(0, 0)] coordinateWithOffset:CGVectorMake(x, y)];
}
- (void)tap:(CGFloat)x :(CGFloat)y { [[self x:x y:y] tap]; [NSThread sleepForTimeInterval:1]; }
- (void)draw:(CGFloat)x :(CGFloat)y to:(CGFloat)x2 :(CGFloat)y2 {
    [[self x:x y:y] pressForDuration:0.1 thenDragToCoordinate:[self x:x2 y:y2]];
}
- (void)alive:(NSString *)when { XCTAssertEqual(app.state, XCUIApplicationStateRunningForeground, @"%@", when); }

- (void)testUse {
    self.continueAfterFailure = NO;
    app = [[XCUIApplication alloc] initWithBundleIdentifier:@"io.github.isnotnullable.whiteroom"];
    app.launchEnvironment = @{ @"SDL_EVENT_LOGGING": @"1" };      /* see app.txt */
    [app launch];
    [self shot:@"start" after:5];
    [self draw:80 :380 to:300 :520];
    [self shot:@"stroke" after:1];
    [self tap:119 :97];                        /* Undo. XCTest's two fingers would land outside the picture */
    [self shot:@"undone" after:1];
    [self tap:177 :97];                        /* Redo */
    [self draw:80 :520 to:300 :400];
    [self shot:@"second-stroke" after:1];
    [app pinchWithScale:2 velocity:2];
    [self shot:@"zoomed" after:1];
    [self alive:@"gestures"];

    /* Away, ended by the system, and back. */
    [XCUIDevice.sharedDevice pressButton:XCUIDeviceButtonHome];
    [NSThread sleepForTimeInterval:3];
    [app terminate];
    [app launch];
    [self shot:@"recovered" after:5];
    XCUIDevice.sharedDevice.orientation = UIDeviceOrientationLandscapeLeft;
    [self shot:@"sideways" after:3];
    XCUIDevice.sharedDevice.orientation = UIDeviceOrientationPortrait;
    [NSThread sleepForTimeInterval:3];

    [self tap:45 :97];                         /* Menu */
    [self tap:360 :149];                       /* View */
    [self shot:@"menu" after:1];
    [self tap:170 :466];                       /* Material and shader workspace */
    [self shot:@"model" after:15];
    [self alive:@"the 3D view"];
    [self tap:45 :97];
    [self tap:360 :149];
    [self tap:170 :466];

    [self tap:45 :97];
    [self tap:34 :149];                        /* File */
    [self shot:@"file" after:1];
    [self tap:110 :401];                       /* Save as / Export */
    [self shot:@"save" after:1];
    [self tap:201 :526];                       /* Export a copy */
    [self shot:@"export" after:15];
    [self alive:@"exporting"];
}
@end
