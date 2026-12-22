#import <UIKit/UIKit.h>
#include <stdio.h>
#include <string.h>
// What a game that is busy loading does with a request to close or to go to the background.
// The first argument picks the case (tools/test_shutdown_watchdog.py):
//   (none)        loops for ever inside didFinishLaunching: the app cannot take a close request yet
//   after-launch  loops for ever from a timer once launched (Minecraft PE draws its loading screen
//                 in a loop until its assets are in): the request is queued but never delivered
//   leave         takes 1 s to launch, and the player leaves during it
// Nothing was being saved in the first two, so neither close is a crash, as on iOS.
static const char *gCase = "";
static void spin(double seconds) {
    volatile unsigned counter = 0;
    const double end = seconds > 0 ? [NSDate timeIntervalSinceReferenceDate] + seconds : 0;
    for (;;) { ++counter; if (end && !(counter & 0xFFF) && [NSDate timeIntervalSinceReferenceDate] >= end) return; }
}
@interface AppDelegate : UIResponder <UIApplicationDelegate>
@end
@implementation AppDelegate
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)options {
    puts("LOADING_STARTED"); fflush(stdout);
    if (!strcmp(gCase, "after-launch"))
        [NSTimer scheduledTimerWithTimeInterval:0.05 target:self selector:@selector(load:) userInfo:nil repeats:NO];
    else spin(!strcmp(gCase, "leave") ? 1 : 0);
    puts("LAUNCHED"); fflush(stdout);
    return YES;
}
- (void)load:(NSTimer *)timer { puts("LOADING_AFTER_LAUNCH"); fflush(stdout); spin(0); }
- (void)applicationDidEnterBackground:(UIApplication *)app { puts("ENTERED_BACKGROUND"); fflush(stdout); }
- (void)applicationWillEnterForeground:(UIApplication *)app { puts("ENTERED_FOREGROUND"); fflush(stdout); }
- (void)applicationWillTerminate:(UIApplication *)app {
    puts("LOADING_TERMINATION_ENTERED"); fflush(stdout);
}
@end
int main(int argc, char **argv) {
    if (argc > 1) gCase = argv[1];
    @autoreleasepool { return UIApplicationMain(argc, argv, nil, @"AppDelegate"); }
}
