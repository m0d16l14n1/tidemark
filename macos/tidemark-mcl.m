// SPDX-License-Identifier: GPL-2.0-or-later
// tidemark-mcl: macOS's battery charge limit ("Manual Charge Limit", System Settings > Battery > Charging) from the
// command line. It talks to the same client System Settings uses, PowerUI.framework's PowerUISmartChargeClient (via
// PowerUIAgent). The route was documented by charlie0129/batt (pkg/powerui).
//
// Build: clang -O2 -fobjc-arc -framework Foundation -o tidemark-mcl tidemark-mcl.m
//   tidemark-mcl get              "limit=80 enabled=1" (no root needed)
//   tidemark-mcl limits           the targets the slider offers
//   tidemark-mcl set N            80-99 through the client (what the slider does); 100 = off
//   sudo tidemark-mcl set N       10-79 too: root's com.apple.smartcharging.topoffprotection preferences plus the
//                                 reload notification (macOS 27 only; batt's documented route below the slider minimum)
#import <Foundation/Foundation.h>
#import <dlfcn.h>
#import <notify.h>
#import <objc/message.h>
#import <unistd.h>

static id client(void)
{
    if (!dlopen("/System/Library/PrivateFrameworks/PowerUI.framework/Versions/A/PowerUI", RTLD_NOW))
        return nil;
    Class cls = NSClassFromString(@"PowerUISmartChargeClient");
    if (!cls)
        return nil;
    id c = ((id (*)(id, SEL, id))objc_msgSend)([cls alloc], sel_registerName("initWithClientName:"), @"tidemark-mcl");
    for (NSString *s in @[@"getMCLLimitWithError:", @"setMCLLimit:error:", @"isMCLCurrentlyEnabled:", @"disableMCL:",
                          @"availableChargeLimitsWithError:"])
        if (![c respondsToSelector:NSSelectorFromString(s)])
            return nil;
    return c;
}

static int fail(NSString *what, NSError *e)
{
    fprintf(stderr, "tidemark-mcl: %s%s%s\n", what.UTF8String, e ? ": " : "", e ? e.description.UTF8String : "");
    return 1;
}

static int get(id c)
{
    NSError *e = nil;
    unsigned char v = ((unsigned char (*)(id, SEL, NSError **))objc_msgSend)(c, sel_registerName("getMCLLimitWithError:"), &e);
    if (e)
        return fail(@"getMCLLimit", e);
    unsigned long long on = ((unsigned long long (*)(id, SEL, NSError **))objc_msgSend)(c, sel_registerName("isMCLCurrentlyEnabled:"), &e);
    if (e)
        return fail(@"isMCLCurrentlyEnabled", e);
    printf("limit=%d enabled=%d\n", on ? v : 100, on ? 1 : 0);
    return 0;
}

static int set_prefs(int n)
{
    CFStringRef d = CFSTR("com.apple.smartcharging.topoffprotection");
    if (NSProcessInfo.processInfo.operatingSystemVersion.majorVersion != 27)
        return fail(@"limits below 80 % are only known to work this way on macOS 27", nil);
    CFPreferencesSetValue(CFSTR("MCLFeatureState"), (__bridge CFNumberRef)@1, d, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    CFPreferencesSetValue(CFSTR("mclLimitValue"), (__bridge CFNumberRef)@(n), d, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    if (!CFPreferencesSynchronize(d, kCFPreferencesCurrentUser, kCFPreferencesAnyHost))
        return fail(@"could not save the preferences", nil);
    return notify_post("com.apple.smartcharging.defaultschanged") == NOTIFY_STATUS_OK ? 0 : fail(@"notify_post", nil);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        id c = client();
        if (!c)
            return fail(@"PowerUISmartChargeClient is not available on this macOS", nil);
        NSString *cmd = argc > 1 ? @(argv[1]) : @"get";
        NSError *e = nil;
        if ([cmd isEqual:@"get"])
            return get(c);
        if ([cmd isEqual:@"limits"]) {
            NSArray *a = ((id (*)(id, SEL, NSError **))objc_msgSend)(c, sel_registerName("availableChargeLimitsWithError:"), &e);
            if (!a)
                return fail(@"availableChargeLimits", e);
            printf("%s\n", [[a componentsJoinedByString:@" "] UTF8String]);
            return 0;
        }
        if ([cmd isEqual:@"set"] && argc > 2) {
            int n = atoi(argv[2]);
            if (n < 10 || n > 100)
                return fail(@"limit: 10-100 (100 = off)", nil);
            BOOL ok = YES;
            if (n == 100)
                ok = ((BOOL (*)(id, SEL, NSError **))objc_msgSend)(c, sel_registerName("disableMCL:"), &e);
            else if (n >= 80) {
                // From "off" the feature is switched on first (batt: enableMCL:), then the target set
                unsigned long long on = ((unsigned long long (*)(id, SEL, NSError **))objc_msgSend)(c, sel_registerName("isMCLCurrentlyEnabled:"), &e);
                e = nil;
                if (!on && [c respondsToSelector:sel_registerName("enableMCL:")])
                    ok = ((BOOL (*)(id, SEL, NSError **))objc_msgSend)(c, sel_registerName("enableMCL:"), &e);
                if (ok && !e)
                    ok = ((BOOL (*)(id, SEL, unsigned char, NSError **))objc_msgSend)(c, sel_registerName("setMCLLimit:error:"), (unsigned char)n, &e);
            } else if (geteuid() == 0)
                ok = set_prefs(n) == 0;
            else
                return fail(@"limits below 80 % need sudo", nil);
            if (!ok || e)
                return fail(@"set", e);
            // Read it back (PowerUIAgent may take a moment); a mismatch is a failure, so callers never assume it took
            for (int i = 0; i < 10; i++) {
                unsigned char v = ((unsigned char (*)(id, SEL, NSError **))objc_msgSend)(c, sel_registerName("getMCLLimitWithError:"), &e);
                unsigned long long on = ((unsigned long long (*)(id, SEL, NSError **))objc_msgSend)(c, sel_registerName("isMCLCurrentlyEnabled:"), &e);
                if ((n == 100 && !on) || (n < 100 && on && v == n))
                    return get(c);
                usleep(300000);
            }
            get(c);
            return fail([NSString stringWithFormat:@"macOS did not take %d %%", n], nil);
        }
        fprintf(stderr, "usage: tidemark-mcl get | limits | set 10-100\n");
        return 2;
    }
}
