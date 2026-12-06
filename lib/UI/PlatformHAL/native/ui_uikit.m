#if defined(__APPLE__) && TARGET_OS_IPHONE

@import Foundation;
@import QuartzCore;
@import UIKit;

#include "ui_native.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern int joyeer_entry_run(int argc, char** argv);

#define JOYEER_UI_MAX_WINDOWS 64u
#define JOYEER_UI_MAX_TOUCHES 16u

typedef struct IosWindowSlot {
    uint32_t generation;
    bool occupied;
    JoyeerUiAppleWindow* window;
} IosWindowSlot;

typedef struct IosTouchEntry {
    bool active;
    uint32_t touch_id;
    void* ui_touch;
} IosTouchEntry;

typedef struct IosLaunchArgs {
    int argc;
    char** argv;
} IosLaunchArgs;

static pthread_mutex_t g_ios_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ios_cond = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t g_ios_render_lock = PTHREAD_MUTEX_INITIALIZER;

static IosWindowSlot g_ios_slots[JOYEER_UI_MAX_WINDOWS];
static JoyeerUiAppleWindow* g_ios_host_window = NULL;
static CADisplayLink* g_ios_display_link = nil;
static bool g_ios_animating = false;
static IosTouchEntry g_ios_touches[JOYEER_UI_MAX_TOUCHES];
static uint32_t g_ios_next_touch_id = 1u;

static void ios_write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void ios_write_u64_le(uint8_t* dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) dst[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
}

static void ios_write_f32_le(uint8_t* dst, float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    ios_write_u32_le(dst, bits);
}

static int64_t ios_encode_handle(uint32_t slot, uint32_t generation) {
    return ((int64_t)generation << 16) | (int64_t)(slot + 1u);
}

static bool ios_decode_handle(int64_t handle, uint32_t* out_slot, uint32_t* out_gen) {
    if (handle <= 0) return false;
    uint32_t slot_plus_one = (uint32_t)(handle & 0xFFFF);
    uint32_t gen = (uint32_t)(((uint64_t)handle >> 16) & 0xFFFFFFFFu);
    if (slot_plus_one == 0 || slot_plus_one > JOYEER_UI_MAX_WINDOWS || gen == 0) return false;
    *out_slot = slot_plus_one - 1u;
    *out_gen = gen;
    return true;
}

static JoyeerUiAppleWindow* ios_lookup_locked(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!ios_decode_handle(handle, &slot, &gen)) return NULL;
    if (!g_ios_slots[slot].occupied || g_ios_slots[slot].generation != gen) return NULL;
    return g_ios_slots[slot].window;
}

uint64_t joyeer_ui_monotonic_ns(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

float joyeer_ui_bits_to_f32(uint32_t bits) {
    float v = 0.0f;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static void ios_push_event_locked(
    JoyeerUiAppleWindow* win,
    uint32_t kind, uint32_t modifiers,
    float x, float y, uint32_t a, uint32_t b) {
    if (!win) return;
    JoyeerUiEventRecord rec;
    rec.kind = kind;
    ios_write_u32_le(rec.bytes + 0, kind);
    ios_write_u32_le(rec.bytes + 4, modifiers);
    ios_write_f32_le(rec.bytes + 8, x);
    ios_write_f32_le(rec.bytes + 12, y);
    ios_write_u32_le(rec.bytes + 16, a);
    ios_write_u32_le(rec.bytes + 20, b);
    ios_write_u64_le(rec.bytes + 24, joyeer_ui_monotonic_ns());

    if (win->event_count > 0 &&
        (kind == JOYEER_UI_EVENT_RESIZED || kind == JOYEER_UI_EVENT_TOUCH_MOVED)) {
        uint32_t tail = (win->event_head + win->event_count - 1u) % JOYEER_UI_EVENT_QUEUE_CAP;
        if (win->events[tail].kind == kind &&
            (kind != JOYEER_UI_EVENT_TOUCH_MOVED ||
             memcmp(win->events[tail].bytes + 16, rec.bytes + 16, 4) == 0)) {
            win->events[tail] = rec;
            pthread_cond_signal(&g_ios_cond);
            return;
        }
    }
    if (win->event_count == JOYEER_UI_EVENT_QUEUE_CAP) {
        if (win->events[win->event_head].kind == JOYEER_UI_EVENT_CLOSE_REQUESTED) {
            pthread_cond_signal(&g_ios_cond);
            return;
        }
        win->event_head = (win->event_head + 1u) % JOYEER_UI_EVENT_QUEUE_CAP;
        win->event_count -= 1u;
    }
    uint32_t idx = (win->event_head + win->event_count) % JOYEER_UI_EVENT_QUEUE_CAP;
    win->events[idx] = rec;
    win->event_count += 1u;
    pthread_cond_signal(&g_ios_cond);
}

static uint32_t ios_register_touch(UITouch* touch) {
    void* ptr = (void*)touch;
    for (uint32_t i = 0; i < JOYEER_UI_MAX_TOUCHES; ++i) {
        if (g_ios_touches[i].active && g_ios_touches[i].ui_touch == ptr) {
            return g_ios_touches[i].touch_id;
        }
    }
    for (uint32_t i = 0; i < JOYEER_UI_MAX_TOUCHES; ++i) {
        if (!g_ios_touches[i].active) {
            uint32_t id = g_ios_next_touch_id++;
            if (id == 0) id = g_ios_next_touch_id++;
            g_ios_touches[i].active = true;
            g_ios_touches[i].touch_id = id;
            g_ios_touches[i].ui_touch = ptr;
            return id;
        }
    }
    return 0;
}

static uint32_t ios_lookup_touch(UITouch* touch, bool remove) {
    void* ptr = (void*)touch;
    for (uint32_t i = 0; i < JOYEER_UI_MAX_TOUCHES; ++i) {
        if (g_ios_touches[i].active && g_ios_touches[i].ui_touch == ptr) {
            uint32_t id = g_ios_touches[i].touch_id;
            if (remove) {
                g_ios_touches[i].active = false;
                g_ios_touches[i].ui_touch = NULL;
            }
            return id;
        }
    }
    return 0;
}

static void ios_set_display_link_active(bool active) {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (g_ios_display_link) {
            g_ios_display_link.paused = !active;
        }
    });
}

@interface JoyeerIOSMetalView : UIView {
@public
    JoyeerUiAppleWindow* win;
}
- (void)syncGeometryAndSafeArea;
@end

@implementation JoyeerIOSMetalView

+ (Class)layerClass {
    return [CAMetalLayer class];
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.multipleTouchEnabled = YES;
        self.userInteractionEnabled = YES;
        self.backgroundColor = [UIColor colorWithRed:0.06 green:0.075 blue:0.11 alpha:1.0];
    }
    return self;
}

- (void)syncGeometryAndSafeArea {
    CGRect bounds = self.bounds;
    CGFloat scale = self.traitCollection.displayScale;
    if (scale <= 0.0) scale = self.contentScaleFactor;
    if (scale <= 0.0) scale = 2.0;

    CAMetalLayer* metalLayer = (CAMetalLayer*)self.layer;
    metalLayer.contentsScale = scale;
    uint32_t lw = bounds.size.width > 0.0 ? (uint32_t)llround(bounds.size.width) : 0u;
    uint32_t lh = bounds.size.height > 0.0 ? (uint32_t)llround(bounds.size.height) : 0u;
    uint32_t pw = (uint32_t)llround(bounds.size.width * scale);
    uint32_t ph = (uint32_t)llround(bounds.size.height * scale);
    UIEdgeInsets insets = self.safeAreaInsets;

    pthread_mutex_lock(&g_ios_render_lock);
    if (pw > 0 && ph > 0) {
        metalLayer.drawableSize = CGSizeMake(pw, ph);
    }
    pthread_mutex_lock(&g_ios_lock);
    if (win) {
        bool sizeChanged = (win->logical_width != lw || win->logical_height != lh ||
                            win->physical_width != pw || win->physical_height != ph ||
                            fabsf(win->dpi_scale - (float)scale) > 0.001f);
        bool safeChanged = (fabsf(win->safe_top - (float)insets.top) > 0.25f ||
                            fabsf(win->safe_right - (float)insets.right) > 0.25f ||
                            fabsf(win->safe_bottom - (float)insets.bottom) > 0.25f ||
                            fabsf(win->safe_left - (float)insets.left) > 0.25f);
        win->logical_width = lw;
        win->logical_height = lh;
        win->physical_width = pw;
        win->physical_height = ph;
        win->dpi_scale = (float)scale;
        win->safe_top = (float)insets.top;
        win->safe_right = (float)insets.right;
        win->safe_bottom = (float)insets.bottom;
        win->safe_left = (float)insets.left;
        if (sizeChanged) {
            ios_push_event_locked(win, JOYEER_UI_EVENT_RESIZED, 0, 0.0f, 0.0f, pw, ph);
        }
        if (safeChanged) {
            ios_push_event_locked(win, JOYEER_UI_EVENT_SAFE_AREA, 0, 0.0f, 0.0f, 0, 0);
        }
    }
    pthread_mutex_unlock(&g_ios_lock);
    pthread_mutex_unlock(&g_ios_render_lock);
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [self syncGeometryAndSafeArea];
}

- (void)safeAreaInsetsDidChange {
    [super safeAreaInsetsDidChange];
    [self syncGeometryAndSafeArea];
}

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    (void)event;
    pthread_mutex_lock(&g_ios_lock);
    for (UITouch* t in touches) {
        uint32_t tid = ios_register_touch(t);
        CGPoint p = [t locationInView:self];
        ios_push_event_locked(win, JOYEER_UI_EVENT_TOUCH_BEGAN, 0, (float)p.x, (float)p.y, tid, 0);
    }
    pthread_mutex_unlock(&g_ios_lock);
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    (void)event;
    pthread_mutex_lock(&g_ios_lock);
    for (UITouch* t in touches) {
        uint32_t tid = ios_lookup_touch(t, false);
        if (tid == 0) tid = ios_register_touch(t);
        CGPoint p = [t locationInView:self];
        ios_push_event_locked(win, JOYEER_UI_EVENT_TOUCH_MOVED, 0, (float)p.x, (float)p.y, tid, 0);
    }
    pthread_mutex_unlock(&g_ios_lock);
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    (void)event;
    pthread_mutex_lock(&g_ios_lock);
    for (UITouch* t in touches) {
        uint32_t tid = ios_lookup_touch(t, true);
        CGPoint p = [t locationInView:self];
        ios_push_event_locked(win, JOYEER_UI_EVENT_TOUCH_ENDED, 0, (float)p.x, (float)p.y, tid, 0);
    }
    pthread_mutex_unlock(&g_ios_lock);
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    (void)event;
    pthread_mutex_lock(&g_ios_lock);
    for (UITouch* t in touches) {
        uint32_t tid = ios_lookup_touch(t, true);
        CGPoint p = [t locationInView:self];
        ios_push_event_locked(win, JOYEER_UI_EVENT_TOUCH_CANCELLED, 0, (float)p.x, (float)p.y, tid, 0);
    }
    pthread_mutex_unlock(&g_ios_lock);
}

@end

@interface JoyeerIOSViewController : UIViewController {
@public
    JoyeerIOSMetalView* metalView;
}
@end

@implementation JoyeerIOSViewController

- (void)loadView {
    JoyeerIOSMetalView* v = [[JoyeerIOSMetalView alloc] initWithFrame:CGRectZero];
    v.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    metalView = v;
    self.view = v;
}

- (UIStatusBarStyle)preferredStatusBarStyle {
    return UIStatusBarStyleLightContent;
}

- (void)onDisplayLink:(CADisplayLink*)link {
    (void)link;
    pthread_mutex_lock(&g_ios_lock);
    if (g_ios_host_window && !g_ios_host_window->backgrounded) {
        ios_push_event_locked(g_ios_host_window, JOYEER_UI_EVENT_WAKE_UP, 0, 0.0f, 0.0f, 0, 0);
    }
    pthread_mutex_unlock(&g_ios_lock);
}

@end

static void* joyeer_ios_thread_main(void* param) {
    IosLaunchArgs* args = (IosLaunchArgs*)param;
    int argc = args ? args->argc : 0;
    char** argv = args ? args->argv : NULL;
    free(args);
    (void)joyeer_entry_run(argc, argv);
    return NULL;
}

static int g_saved_argc = 0;
static char** g_saved_argv = NULL;

@interface JoyeerIOSAppDelegate : UIResponder <UIApplicationDelegate>
@property (strong, nonatomic) UIWindow* window;
@property (strong, nonatomic) JoyeerIOSViewController* rootVC;
@end

@implementation JoyeerIOSAppDelegate

- (BOOL)application:(UIApplication*)application didFinishLaunchingWithOptions:(NSDictionary*)launchOptions {
    (void)application;
    (void)launchOptions;

    CGRect screenBounds = [UIScreen mainScreen].bounds;
    UIWindow* uiWin = [[UIWindow alloc] initWithFrame:screenBounds];
    JoyeerIOSViewController* vc = [[JoyeerIOSViewController alloc] init];
    uiWin.rootViewController = vc;
    [uiWin makeKeyAndVisible];
    self.window = uiWin;
    self.rootVC = vc;

    JoyeerIOSMetalView* metalView = vc->metalView;
    [metalView layoutIfNeeded];

    JoyeerUiAppleWindow* hostWin = (JoyeerUiAppleWindow*)calloc(1, sizeof(JoyeerUiAppleWindow));
    hostWin->native_window = (void*)[uiWin retain];
    hostWin->native_view = (void*)[metalView retain];
    hostWin->metal_layer = (void*)[metalView.layer retain];
    metalView->win = hostWin;
    [metalView syncGeometryAndSafeArea];

    pthread_mutex_lock(&g_ios_lock);
    g_ios_host_window = hostWin;
    pthread_mutex_unlock(&g_ios_lock);

    CADisplayLink* link = [CADisplayLink displayLinkWithTarget:vc selector:@selector(onDisplayLink:)];
    if (@available(iOS 15.0, *)) {
        link.preferredFrameRateRange = CAFrameRateRangeMake(60, 120, 120);
    }
    link.paused = YES;
    [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
    g_ios_display_link = [link retain];

    NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
    [nc addObserver:self selector:@selector(onWillResignActive:)
               name:UIApplicationWillResignActiveNotification object:nil];
    [nc addObserver:self selector:@selector(onDidEnterBackground:)
               name:UIApplicationDidEnterBackgroundNotification object:nil];
    [nc addObserver:self selector:@selector(onWillEnterForeground:)
               name:UIApplicationWillEnterForegroundNotification object:nil];
    [nc addObserver:self selector:@selector(onDidBecomeActive:)
               name:UIApplicationDidBecomeActiveNotification object:nil];
    [nc addObserver:self selector:@selector(onMemoryWarning:)
               name:UIApplicationDidReceiveMemoryWarningNotification object:nil];

    // Launch Joyeer runtime + pure-Joyeer UI AppDriver on a dedicated thread with an 8 MiB stack.
    IosLaunchArgs* args = (IosLaunchArgs*)malloc(sizeof(IosLaunchArgs));
    args->argc = g_saved_argc;
    args->argv = g_saved_argv;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8u * 1024u * 1024u);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    pthread_create(&thread, &attr, joyeer_ios_thread_main, args);
    pthread_attr_destroy(&attr);
    return YES;
}

- (void)onWillResignActive:(NSNotification*)note {
    (void)note;
    pthread_mutex_lock(&g_ios_lock);
    ios_push_event_locked(g_ios_host_window, JOYEER_UI_EVENT_APP_LIFECYCLE, 0,
                          0.0f, 0.0f, JOYEER_UI_LIFECYCLE_INACTIVE, 0);
    pthread_mutex_unlock(&g_ios_lock);
}

- (void)onDidEnterBackground:(NSNotification*)note {
    (void)note;
    // Acquire render lock so any in-flight Metal submission completes before returning to UIKit.
    pthread_mutex_lock(&g_ios_render_lock);
    pthread_mutex_lock(&g_ios_lock);
    if (g_ios_host_window) {
        g_ios_host_window->backgrounded = true;
        ios_push_event_locked(g_ios_host_window, JOYEER_UI_EVENT_APP_LIFECYCLE, 0,
                              0.0f, 0.0f, JOYEER_UI_LIFECYCLE_BACKGROUND, 0);
    }
    if (g_ios_display_link) g_ios_display_link.paused = YES;
    g_ios_animating = false;
    pthread_mutex_unlock(&g_ios_lock);
    pthread_mutex_unlock(&g_ios_render_lock);
}

- (void)onWillEnterForeground:(NSNotification*)note {
    (void)note;
    pthread_mutex_lock(&g_ios_render_lock);
    pthread_mutex_lock(&g_ios_lock);
    if (g_ios_host_window) {
        g_ios_host_window->backgrounded = false;
        ios_push_event_locked(g_ios_host_window, JOYEER_UI_EVENT_APP_LIFECYCLE, 0,
                              0.0f, 0.0f, JOYEER_UI_LIFECYCLE_ACTIVE, 0);
    }
    pthread_mutex_unlock(&g_ios_lock);
    pthread_mutex_unlock(&g_ios_render_lock);
    [self.rootVC->metalView syncGeometryAndSafeArea];
}

- (void)onDidBecomeActive:(NSNotification*)note {
    (void)note;
    pthread_mutex_lock(&g_ios_lock);
    if (g_ios_host_window) {
        g_ios_host_window->backgrounded = false;
        ios_push_event_locked(g_ios_host_window, JOYEER_UI_EVENT_APP_LIFECYCLE, 0,
                              0.0f, 0.0f, JOYEER_UI_LIFECYCLE_ACTIVE, 0);
    }
    pthread_mutex_unlock(&g_ios_lock);
}

- (void)onMemoryWarning:(NSNotification*)note {
    (void)note;
    pthread_mutex_lock(&g_ios_lock);
    ios_push_event_locked(g_ios_host_window, JOYEER_UI_EVENT_APP_LIFECYCLE, 0,
                          0.0f, 0.0f, JOYEER_UI_LIFECYCLE_MEMORY_WARNING, 0);
    pthread_mutex_unlock(&g_ios_lock);
}

@end

int joyeer_ios_application_main(int argc, char* argv[]) {
    g_saved_argc = argc;
    g_saved_argv = argv;
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([JoyeerIOSAppDelegate class]));
    }
}

/* ---- PlatformHAL C ABI implementation (Joyeer thread) ---- */

int64_t joyeer_ui_window_create(
    const uint8_t* title_utf8, int64_t title_len,
    int32_t logical_width, int32_t logical_height,
    uint32_t flags) {
    (void)title_utf8;
    if (logical_width <= 0 || logical_height <= 0 || title_len < 0) return 0;

    pthread_mutex_lock(&g_ios_render_lock);
    if (!joyeer_ui_internal_metal_acquire()) {
        pthread_mutex_unlock(&g_ios_render_lock);
        return 0;
    }

    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = g_ios_host_window;
    if (!win) {
        win = (JoyeerUiAppleWindow*)calloc(1, sizeof(JoyeerUiAppleWindow));
        win->flags = flags | JOYEER_UI_WINDOW_HIDDEN;
        win->logical_width = (uint32_t)logical_width;
        win->logical_height = (uint32_t)logical_height;
        win->dpi_scale = 2.0f;
        win->physical_width = (uint32_t)(logical_width * 2);
        win->physical_height = (uint32_t)(logical_height * 2);
    } else {
        win->flags = flags;
    }

    int64_t handle = 0;
    for (uint32_t i = 0; i < JOYEER_UI_MAX_WINDOWS; ++i) {
        if (!g_ios_slots[i].occupied) {
            uint32_t gen = g_ios_slots[i].generation + 1u;
            if (gen == 0) gen = 1u;
            g_ios_slots[i].generation = gen;
            g_ios_slots[i].occupied = true;
            g_ios_slots[i].window = win;
            win->slot_index = i;
            win->generation = gen;
            handle = ios_encode_handle(i, gen);
            break;
        }
    }
    pthread_mutex_unlock(&g_ios_lock);

    if (handle == 0 || !joyeer_ui_internal_metal_window_attach(win)) {
        joyeer_ui_internal_metal_release();
        pthread_mutex_unlock(&g_ios_render_lock);
        return 0;
    }
    pthread_mutex_unlock(&g_ios_render_lock);
    return handle;
}

void joyeer_ui_window_destroy(int64_t window) {
    uint32_t slot = 0, gen = 0;
    if (!ios_decode_handle(window, &slot, &gen)) return;

    JoyeerUiAppleWindow* victim = NULL;
    pthread_mutex_lock(&g_ios_render_lock);
    pthread_mutex_lock(&g_ios_lock);
    if (g_ios_slots[slot].occupied && g_ios_slots[slot].generation == gen) {
        victim = g_ios_slots[slot].window;
        g_ios_slots[slot].occupied = false;
        g_ios_slots[slot].window = NULL;
    }
    pthread_mutex_unlock(&g_ios_lock);

    if (victim) {
        joyeer_ui_internal_metal_window_detach(victim);
        if (victim != g_ios_host_window) {
            free(victim);
        }
        joyeer_ui_internal_metal_release();
    }
    pthread_mutex_unlock(&g_ios_render_lock);
}

int32_t joyeer_ui_window_metrics(int64_t window, uint8_t* out_metrics_20b) {
    if (!out_metrics_20b) return JOYEER_UI_ERR_INVALID_ARGUMENT;
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    if (!win) {
        pthread_mutex_unlock(&g_ios_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    ios_write_u32_le(out_metrics_20b + 0, win->logical_width);
    ios_write_u32_le(out_metrics_20b + 4, win->logical_height);
    ios_write_u32_le(out_metrics_20b + 8, win->physical_width);
    ios_write_u32_le(out_metrics_20b + 12, win->physical_height);
    ios_write_f32_le(out_metrics_20b + 16, win->dpi_scale);
    pthread_mutex_unlock(&g_ios_lock);
    return JOYEER_UI_OK;
}

int32_t joyeer_ui_window_safe_area(int64_t window, uint8_t* out_insets_16b) {
    if (!out_insets_16b) return JOYEER_UI_ERR_INVALID_ARGUMENT;
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    if (!win) {
        pthread_mutex_unlock(&g_ios_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    ios_write_f32_le(out_insets_16b + 0, win->safe_top);
    ios_write_f32_le(out_insets_16b + 4, win->safe_right);
    ios_write_f32_le(out_insets_16b + 8, win->safe_bottom);
    ios_write_f32_le(out_insets_16b + 12, win->safe_left);
    pthread_mutex_unlock(&g_ios_lock);
    return JOYEER_UI_OK;
}

int32_t joyeer_ui_window_wait_events(int64_t window, int32_t timeout_ms) {
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    if (!win) {
        pthread_mutex_unlock(&g_ios_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }

    const bool want_anim = (timeout_ms > 0) && !win->backgrounded;
    if (want_anim != g_ios_animating) {
        g_ios_animating = want_anim;
        ios_set_display_link_active(want_anim);
    }

    if (win->event_count > 0 || win->task_count > 0) {
        pthread_mutex_unlock(&g_ios_lock);
        return 1;
    }
    if (timeout_ms == 0) {
        pthread_mutex_unlock(&g_ios_lock);
        return 0;
    }

    if (timeout_ms < 0) {
        while ((win = ios_lookup_locked(window)) != NULL &&
               win->event_count == 0 && win->task_count == 0) {
            pthread_cond_wait(&g_ios_cond, &g_ios_lock);
        }
    } else {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        int64_t add_ns = (int64_t)timeout_ms * 1000000ll;
        ts.tv_sec += (time_t)(add_ns / 1000000000ll);
        ts.tv_nsec += (long)(add_ns % 1000000000ll);
        if (ts.tv_nsec >= 1000000000l) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000l;
        }
        while ((win = ios_lookup_locked(window)) != NULL &&
               win->event_count == 0 && win->task_count == 0) {
            if (pthread_cond_timedwait(&g_ios_cond, &g_ios_lock, &ts) == ETIMEDOUT) {
                break;
            }
        }
    }

    win = ios_lookup_locked(window);
    if (!win) {
        pthread_mutex_unlock(&g_ios_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    int32_t ready = (win->event_count > 0 || win->task_count > 0) ? 1 : 0;
    pthread_mutex_unlock(&g_ios_lock);
    return ready;
}

int32_t joyeer_ui_window_poll_event(int64_t window, uint8_t* out_event_32b) {
    if (!out_event_32b) return JOYEER_UI_ERR_INVALID_ARGUMENT;
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    if (!win) {
        pthread_mutex_unlock(&g_ios_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (win->event_count == 0) {
        pthread_mutex_unlock(&g_ios_lock);
        return 0;
    }
    memcpy(out_event_32b, win->events[win->event_head].bytes, JOYEER_UI_EVENT_BYTES);
    win->event_head = (win->event_head + 1u) % JOYEER_UI_EVENT_QUEUE_CAP;
    win->event_count -= 1u;
    pthread_mutex_unlock(&g_ios_lock);
    return 1;
}

int32_t joyeer_ui_window_wake_up(int64_t window) {
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    if (!win) {
        pthread_mutex_unlock(&g_ios_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    ios_push_event_locked(win, JOYEER_UI_EVENT_WAKE_UP, 0, 0.0f, 0.0f, 0, 0);
    pthread_mutex_unlock(&g_ios_lock);
    return JOYEER_UI_OK;
}

int32_t joyeer_ui_window_complete_task(int64_t window, int64_t task_id) {
    if (task_id <= 0) return JOYEER_UI_ERR_INVALID_ARGUMENT;
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    if (!win) {
        pthread_mutex_unlock(&g_ios_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (win->task_count < JOYEER_UI_TASK_QUEUE_CAP) {
        uint32_t idx = (win->task_head + win->task_count) % JOYEER_UI_TASK_QUEUE_CAP;
        win->completed_tasks[idx] = task_id;
        win->task_count += 1u;
    }
    ios_push_event_locked(win, JOYEER_UI_EVENT_WAKE_UP, 0, 0.0f, 0.0f, 0, 0);
    pthread_mutex_unlock(&g_ios_lock);
    return JOYEER_UI_OK;
}

int64_t joyeer_ui_window_poll_completed_task(int64_t window) {
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    if (!win) {
        pthread_mutex_unlock(&g_ios_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (win->task_count == 0) {
        pthread_mutex_unlock(&g_ios_lock);
        return 0;
    }
    int64_t id = win->completed_tasks[win->task_head];
    win->task_head = (win->task_head + 1u) % JOYEER_UI_TASK_QUEUE_CAP;
    win->task_count -= 1u;
    pthread_mutex_unlock(&g_ios_lock);
    return id;
}

int32_t joyeer_ui_atlas_create(
    int64_t window, uint32_t atlas_id,
    uint32_t width, uint32_t height, uint32_t format) {
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    pthread_mutex_unlock(&g_ios_lock);
    if (!win) return JOYEER_UI_ERR_INVALID_HANDLE;
    pthread_mutex_lock(&g_ios_render_lock);
    int32_t res = joyeer_ui_internal_atlas_create(atlas_id, width, height, format);
    pthread_mutex_unlock(&g_ios_render_lock);
    return res;
}

int32_t joyeer_ui_atlas_upload(
    int64_t window, uint32_t atlas_id,
    uint32_t x, uint32_t y, uint32_t width, uint32_t height,
    const uint8_t* pixels, int64_t pixels_len) {
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    pthread_mutex_unlock(&g_ios_lock);
    if (!win) return JOYEER_UI_ERR_INVALID_HANDLE;
    pthread_mutex_lock(&g_ios_render_lock);
    int32_t res = joyeer_ui_internal_atlas_upload(atlas_id, x, y, width, height, pixels, pixels_len);
    pthread_mutex_unlock(&g_ios_render_lock);
    return res;
}

int32_t joyeer_ui_frame_submit(
    int64_t window,
    float clear_r, float clear_g, float clear_b, float clear_a,
    const uint8_t* quads, int64_t quad_count,
    const uint8_t* shadows, int64_t shadow_count,
    const uint8_t* mono_sprites, int64_t mono_count,
    const uint8_t* poly_sprites, int64_t poly_count) {
    if (quad_count < 0 || shadow_count < 0 || mono_count < 0 || poly_count < 0) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }
    if ((quad_count > 0 && !quads) || (shadow_count > 0 && !shadows) ||
        (mono_count > 0 && !mono_sprites) || (poly_count > 0 && !poly_sprites)) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }
    pthread_mutex_lock(&g_ios_render_lock);
    pthread_mutex_lock(&g_ios_lock);
    JoyeerUiAppleWindow* win = ios_lookup_locked(window);
    bool bg = win ? win->backgrounded : true;
    pthread_mutex_unlock(&g_ios_lock);
    if (!win) {
        pthread_mutex_unlock(&g_ios_render_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (bg) {
        pthread_mutex_unlock(&g_ios_render_lock);
        return JOYEER_UI_OK;
    }
    int32_t res = joyeer_ui_internal_metal_submit(
        win, clear_r, clear_g, clear_b, clear_a,
        quads, quad_count, shadows, shadow_count,
        mono_sprites, mono_count, poly_sprites, poly_count);
    pthread_mutex_unlock(&g_ios_render_lock);
    return res;
}

#endif /* defined(__APPLE__) && TARGET_OS_IPHONE */
