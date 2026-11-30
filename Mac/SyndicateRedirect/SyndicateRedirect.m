// SyndicateRedirect.dylib: loaded into Fortnite (an iOS build running on an Apple Silicon Mac) by Syndicate for Mac.
//
// 1. Epic Games traffic goes to the Syndicate backend on your PC: every http(s) request to *.epicgames.com/.net/.dev
//    becomes http://<pc>:<port>/<same path> (NSURLRequest / NSMutableURLRequest), and those host names resolve to the
//    PC (getaddrinfo), so nothing reaches the internet.
// 2. Keyboard + mouse (and any real controller) drive one game controller (GameController's snapshot controller), so
//    builds that support controllers can be played without touch. ` (grave accent) captures / releases the mouse.
//
// Settings: ~/Library/Application Support/Syndicate/redirect.json, written by the app before each launch:
//   {"host":"192.168.1.20","port":3551,"controls":"both"|"keyboard"|"controller","sensitivity":1.0,"invertY":false}
// Log: ~/Library/Logs/Syndicate/redirect.log
#import <Foundation/Foundation.h>
#import <GameController/GameController.h>
#import <objc/runtime.h>
#import <arpa/inet.h>
#import <dlfcn.h>
#import <netdb.h>
#import <pwd.h>
#import <stdatomic.h>
#import <unistd.h>

static NSString *gHost = nil;
static int gPort = 3551;
static NSString *gControls = @"both";
static double gSensitivity = 1.0;
static BOOL gInvertY = NO;
static FILE *gLog = NULL;
static NSMutableSet<NSString *> *gLogged = nil;

static NSString *SynHome(void) {
    struct passwd *pw = getpwuid(getuid());
    return pw && pw->pw_dir ? [NSString stringWithUTF8String:pw->pw_dir] : NSHomeDirectory();
}

static void SynLog(NSString *format, ...) NS_FORMAT_FUNCTION(1, 2);
static void SynLog(NSString *format, ...) {
    if (!gLog) return;
    va_list args;
    va_start(args, format);
    NSString *line = [[NSString alloc] initWithFormat:format arguments:args];
    va_end(args);
    @synchronized(gLogged) {
        fprintf(gLog, "%s %s\n", [[NSDate date].description UTF8String], line.UTF8String);
        fflush(gLog);
    }
}

// Logs a message once (the first time a host or path is seen), so the log stays short.
static void SynLogOnce(NSString *key, NSString *message) {
    @synchronized(gLogged) {
        if (gLogged.count > 400 || [gLogged containsObject:key]) return;
        [gLogged addObject:key];
    }
    SynLog(@"%@", message);
}

static void SynLoadSettings(void) {
    NSString *home = SynHome();
    NSString *logs = [home stringByAppendingPathComponent:@"Library/Logs/Syndicate"];
    [[NSFileManager defaultManager] createDirectoryAtPath:logs withIntermediateDirectories:YES attributes:nil error:nil];
    gLogged = [NSMutableSet set];
    gLog = fopen([[logs stringByAppendingPathComponent:@"redirect.log"] fileSystemRepresentation], "w");
    NSString *path = [home stringByAppendingPathComponent:@"Library/Application Support/Syndicate/redirect.json"];
    NSData *data = [NSData dataWithContentsOfFile:path];
    NSDictionary *json = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    if ([json isKindOfClass:[NSDictionary class]]) {
        if ([json[@"host"] isKindOfClass:[NSString class]] && [json[@"host"] length]) gHost = json[@"host"];
        if ([json[@"port"] isKindOfClass:[NSNumber class]]) gPort = [json[@"port"] intValue];
        if ([json[@"controls"] isKindOfClass:[NSString class]]) gControls = json[@"controls"];
        if ([json[@"sensitivity"] isKindOfClass:[NSNumber class]]) gSensitivity = MAX(0.1, MIN(5.0, [json[@"sensitivity"] doubleValue]));
        if ([json[@"invertY"] isKindOfClass:[NSNumber class]]) gInvertY = [json[@"invertY"] boolValue];
    }
    SynLog(@"Syndicate redirect loaded: backend %@:%d, controls %@ (settings %@)", gHost ?: @"(none)", gPort, gControls,
           json ? @"read" : @"missing");
}

// ---------------------------------------------------------------------------------------------------------------
// 1. Requests to Epic go to the PC.

static BOOL SynIsEpicHost(NSString *host) {
    NSString *h = host.lowercaseString;
    if (!h.length) return NO;
    for (NSString *domain in @[ @"epicgames.com", @"epicgames.net", @"epicgames.dev" ])
        if ([h isEqualToString:domain] || [h hasSuffix:[@"." stringByAppendingString:domain]]) return YES;
    return NO;
}

static NSURL *SynRewrite(NSURL *url) {
    if (!gHost || !url || !SynIsEpicHost(url.host)) return url;
    NSString *scheme = url.scheme.lowercaseString;
    if (![scheme isEqualToString:@"https"] && ![scheme isEqualToString:@"http"]) return url;
    NSURLComponents *parts = [NSURLComponents componentsWithURL:url resolvingAgainstBaseURL:NO];
    if (!parts) return url;
    NSString *from = url.host;
    parts.scheme = @"http";
    parts.host = gHost;
    parts.port = @(gPort);
    NSURL *to = parts.URL ?: url;
    SynLogOnce([from stringByAppendingString:url.path ?: @""], [NSString stringWithFormat:@"request %@%@ -> %@", from, url.path ?: @"", to.host]);
    return to;
}

static IMP gOrigInitWithURL = NULL;
static id SynInitWithURL(id self, SEL _cmd, NSURL *url, NSURLRequestCachePolicy policy, NSTimeInterval timeout) {
    return ((id (*)(id, SEL, NSURL *, NSURLRequestCachePolicy, NSTimeInterval))gOrigInitWithURL)(self, _cmd, SynRewrite(url), policy, timeout);
}

static IMP gOrigSetURL = NULL;
static void SynSetURL(id self, SEL _cmd, NSURL *url) {
    ((void (*)(id, SEL, NSURL *))gOrigSetURL)(self, _cmd, SynRewrite(url));
}

static void SynHookRequests(void) {
    Method init = class_getInstanceMethod([NSURLRequest class], @selector(initWithURL:cachePolicy:timeoutInterval:));
    if (init) gOrigInitWithURL = method_setImplementation(init, (IMP)SynInitWithURL);
    // setURL: is declared on NSMutableURLRequest; replace it there only.
    Method set = class_getInstanceMethod([NSMutableURLRequest class], @selector(setURL:));
    if (set) gOrigSetURL = method_setImplementation(set, (IMP)SynSetURL);
    SynLog(@"request hooks: init %@, setURL %@", init ? @"on" : @"missing", set ? @"on" : @"missing");
}

// Epic host names (web sockets, anything not made with NSURLRequest) resolve to the PC instead of the internet.
static int SynGetAddrInfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res) {
    if (node && gHost) {
        NSString *name = [NSString stringWithUTF8String:node];
        if (name && SynIsEpicHost(name)) {
            SynLogOnce([@"dns " stringByAppendingString:name], [NSString stringWithFormat:@"resolve %@ (port %s) -> %@", name, service ?: "-", gHost]);
            return getaddrinfo(gHost.UTF8String, service, hints, res);
        }
    }
    return getaddrinfo(node, service, hints, res);
}

typedef struct { const void *replacement; const void *replacee; } SynInterpose;
__attribute__((used)) static SynInterpose gInterposers[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)(unsigned long)&SynGetAddrInfo, (const void *)(unsigned long)&getaddrinfo },
};

// ---------------------------------------------------------------------------------------------------------------
// 2. Keyboard + mouse as a game controller.
//
//   W A S D          left stick (move)            mouse            right stick (look)
//   left click       right trigger (fire)         right click      left trigger (aim)
//   space            A (jump)                     Q                B
//   E or R           X (interact / reload)        F                Y
//   left shift       left stick press (sprint)    C or left ctrl   right stick press (crouch)
//   1 / wheel down   left bumper                  2 / wheel up     right bumper
//   arrows           d-pad                        esc              menu
//   tab or M         options (map)                ` (grave)        capture / release the mouse

static GCController *gPad = nil;
static NSMutableSet<NSNumber *> *gKeys = nil;
static atomic_bool gLeftMouse, gRightMouse;
static _Atomic double gMouseX, gMouseY, gWheel;
static double gLookX = 0, gLookY = 0;
static BOOL gCaptured = NO;
static NSArray *(*gOrigControllers)(id, SEL) = NULL;

static NSArray *SynRealControllers(void) {
    NSArray *all = gOrigControllers ? gOrigControllers([GCController class], @selector(controllers)) : @[];
    NSMutableArray *real = [NSMutableArray array];
    for (GCController *c in all) if (c != gPad) [real addObject:c];
    return real;
}

// What the game sees: only the combined controller ("keyboard"/"both"); real ones as they are ("controller").
static NSArray *SynControllers(id self, SEL _cmd) {
    if (!gPad) return gOrigControllers ? gOrigControllers(self, _cmd) : @[];
    return @[ gPad ];
}

static BOOL SynKey(GCKeyCode code) {
    @synchronized(gKeys) { return [gKeys containsObject:@(code)]; }
}

// CoreGraphics' mouse capture, looked up at run time (its headers mark it macOS-only, not Mac Catalyst).
static void SynCapture(BOOL on) {
    typedef int32_t (*Associate)(int32_t);
    typedef int32_t (*Cursor)(uint32_t);
    static Associate associate; static Cursor hide, show; static uint32_t (*mainDisplay)(void);
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        void *cg = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_LAZY);
        associate = (Associate)dlsym(cg, "CGAssociateMouseAndMouseCursorPosition");
        hide = (Cursor)dlsym(cg, "CGDisplayHideCursor");
        show = (Cursor)dlsym(cg, "CGDisplayShowCursor");
        mainDisplay = (uint32_t (*)(void))dlsym(cg, "CGMainDisplayID");
    });
    if (!associate || !hide || !show || !mainDisplay) return;
    gCaptured = on;
    associate(on ? 0 : 1);
    if (on) hide(mainDisplay()); else show(mainDisplay());
    SynLog(@"mouse %@", on ? @"captured" : @"released");
}

static float SynAxis(BOOL minus, BOOL plus) { return (plus ? 1.f : 0.f) - (minus ? 1.f : 0.f); }
static float SynPick(float keyboard, float real) { return fabsf(real) > fabsf(keyboard) ? real : keyboard; }
static float SynButton(BOOL keyboard, GCControllerButtonInput *real) { return MAX(keyboard ? 1.f : 0.f, real ? real.value : 0.f); }

static void SynTick(void) {
    if (!gPad) return;
    GCExtendedGamepad *pad = gPad.extendedGamepad;
    GCExtendedGamepad *real = nil;
    if (![gControls isEqualToString:@"keyboard"])
        for (GCController *c in SynRealControllers()) if (c.extendedGamepad) { real = c.extendedGamepad; break; }

    float lx = SynAxis(SynKey(GCKeyCodeKeyA), SynKey(GCKeyCodeKeyD));
    float ly = SynAxis(SynKey(GCKeyCodeKeyS), SynKey(GCKeyCodeKeyW));
    if (lx && ly) { lx *= 0.7071f; ly *= 0.7071f; }
    [pad.leftThumbstick setValueForXAxis:SynPick(lx, real.leftThumbstick.xAxis.value) yAxis:SynPick(ly, real.leftThumbstick.yAxis.value)];

    // Mouse movement since the last tick becomes a stick deflection that fades out when the mouse stops.
    double dx = atomic_exchange(&gMouseX, 0.0), dy = atomic_exchange(&gMouseY, 0.0);
    gLookX = gLookX * 0.35 + dx * 0.045 * gSensitivity;
    gLookY = gLookY * 0.35 + (gInvertY ? -dy : dy) * 0.045 * gSensitivity;
    float rx = (float)MAX(-1.0, MIN(1.0, gLookX)), ry = (float)MAX(-1.0, MIN(1.0, gLookY));
    [pad.rightThumbstick setValueForXAxis:SynPick(rx, real.rightThumbstick.xAxis.value) yAxis:SynPick(ry, real.rightThumbstick.yAxis.value)];

    [pad.rightTrigger setValue:SynButton(atomic_load(&gLeftMouse), real.rightTrigger)];
    [pad.leftTrigger setValue:SynButton(atomic_load(&gRightMouse), real.leftTrigger)];
    [pad.buttonA setValue:SynButton(SynKey(GCKeyCodeSpacebar), real.buttonA)];
    [pad.buttonB setValue:SynButton(SynKey(GCKeyCodeKeyQ), real.buttonB)];
    [pad.buttonX setValue:SynButton(SynKey(GCKeyCodeKeyE) || SynKey(GCKeyCodeKeyR), real.buttonX)];
    [pad.buttonY setValue:SynButton(SynKey(GCKeyCodeKeyF), real.buttonY)];
    double wheel = atomic_exchange(&gWheel, 0.0);
    [pad.leftShoulder setValue:SynButton(SynKey(GCKeyCodeOne) || wheel < 0, real.leftShoulder)];
    [pad.rightShoulder setValue:SynButton(SynKey(GCKeyCodeTwo) || wheel > 0, real.rightShoulder)];
    [pad.leftThumbstickButton setValue:SynButton(SynKey(GCKeyCodeLeftShift), real.leftThumbstickButton)];
    [pad.rightThumbstickButton setValue:SynButton(SynKey(GCKeyCodeKeyC) || SynKey(GCKeyCodeLeftControl), real.rightThumbstickButton)];
    [pad.dpad setValueForXAxis:SynPick(SynAxis(SynKey(GCKeyCodeLeftArrow), SynKey(GCKeyCodeRightArrow)), real.dpad.xAxis.value)
                         yAxis:SynPick(SynAxis(SynKey(GCKeyCodeDownArrow), SynKey(GCKeyCodeUpArrow)), real.dpad.yAxis.value)];
    [pad.buttonMenu setValue:SynButton(SynKey(GCKeyCodeEscape), real.buttonMenu)];
    [pad.buttonOptions setValue:SynButton(SynKey(GCKeyCodeTab) || SynKey(GCKeyCodeKeyM), real.buttonOptions)];
}

static void SynWatchKeyboard(GCKeyboard *keyboard) {
    keyboard.keyboardInput.keyChangedHandler = ^(GCKeyboardInput *input, GCControllerButtonInput *key, GCKeyCode code, BOOL pressed) {
        if (code == GCKeyCodeGraveAccentAndTilde) { if (pressed) dispatch_async(dispatch_get_main_queue(), ^{ SynCapture(!gCaptured); }); return; }
        @synchronized(gKeys) { if (pressed) [gKeys addObject:@(code)]; else [gKeys removeObject:@(code)]; }
    };
    SynLog(@"keyboard connected");
}

static void SynWatchMouse(GCMouse *mouse) {
    mouse.mouseInput.mouseMovedHandler = ^(GCMouseInput *input, float deltaX, float deltaY) {
        if (!gCaptured) return; // a free cursor clicks the game's buttons; only a captured mouse looks around
        double x = atomic_load(&gMouseX), y = atomic_load(&gMouseY);
        atomic_store(&gMouseX, x + deltaX);
        atomic_store(&gMouseY, y + deltaY);
    };
    mouse.mouseInput.leftButton.pressedChangedHandler = ^(GCControllerButtonInput *button, float value, BOOL pressed) {
        atomic_store(&gLeftMouse, (bool)(pressed && gCaptured));
    };
    mouse.mouseInput.rightButton.pressedChangedHandler = ^(GCControllerButtonInput *button, float value, BOOL pressed) {
        atomic_store(&gRightMouse, (bool)(pressed && gCaptured));
    };
    mouse.mouseInput.scroll.valueChangedHandler = ^(GCControllerDirectionPad *pad, float x, float y) {
        if (y) atomic_store(&gWheel, (double)y);
    };
    SynLog(@"mouse connected");
}

static void SynStartPad(void) {
    if ([gControls isEqualToString:@"controller"]) { SynLog(@"controls: real controllers only"); return; }
    gKeys = [NSMutableSet set];
    gPad = [GCController controllerWithExtendedGamepad];
    gPad.playerIndex = GCControllerPlayerIndex1;
    Method list = class_getClassMethod([GCController class], @selector(controllers));
    if (list) gOrigControllers = (NSArray * (*)(id, SEL))method_setImplementation(list, (IMP)SynControllers);
    NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
    [center addObserverForName:GCKeyboardDidConnectNotification object:nil queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification *note) { SynWatchKeyboard(note.object); }];
    [center addObserverForName:GCMouseDidConnectNotification object:nil queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification *note) { SynWatchMouse(note.object); }];
    if (GCKeyboard.coalescedKeyboard) SynWatchKeyboard(GCKeyboard.coalescedKeyboard);
    for (GCMouse *mouse in GCMouse.mice) SynWatchMouse(mouse);
    NSTimer *tick = [NSTimer timerWithTimeInterval:1.0 / 120.0 repeats:YES block:^(NSTimer *timer) { SynTick(); }];
    [[NSRunLoop mainRunLoop] addTimer:tick forMode:NSRunLoopCommonModes]; // keeps ticking while the mouse drags
    // The game listens for controllers once its engine is up: announce the combined one a few times early on.
    for (double delay = 3; delay <= 30; delay += 9)
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(delay * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            [[NSNotificationCenter defaultCenter] postNotificationName:GCControllerDidConnectNotification object:gPad];
        });
    SynLog(@"controls: %@ (keyboard + mouse%@ as one controller; ` captures the mouse)", gControls,
           [gControls isEqualToString:@"both"] ? @" + real controller" : @"");
}

__attribute__((constructor)) static void SynStart(void) {
    @autoreleasepool {
        SynLoadSettings();
        SynHookRequests();
        dispatch_async(dispatch_get_main_queue(), ^{ SynStartPad(); });
    }
}
