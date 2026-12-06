#if defined(__APPLE__) && !TARGET_OS_IPHONE

@import Cocoa;
@import QuartzCore;

#include "ui_native.h"

#include <math.h>
#include <os/lock.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define JOYEER_UI_MAX_WINDOWS 64u

typedef struct MacWindowSlot {
    uint32_t generation;
    bool occupied;
    JoyeerUiAppleWindow* window;
} MacWindowSlot;

static os_unfair_lock g_mac_lock = OS_UNFAIR_LOCK_INIT;
static MacWindowSlot g_mac_slots[JOYEER_UI_MAX_WINDOWS];

static void mac_write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void mac_write_u64_le(uint8_t* dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) dst[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
}

static void mac_write_f32_le(uint8_t* dst, float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    mac_write_u32_le(dst, bits);
}

static int64_t mac_encode_handle(uint32_t slot, uint32_t generation) {
    return ((int64_t)generation << 16) | (int64_t)(slot + 1u);
}

static bool mac_decode_handle(int64_t handle, uint32_t* out_slot, uint32_t* out_gen) {
    if (handle <= 0) return false;
    uint32_t slot_plus_one = (uint32_t)(handle & 0xFFFF);
    uint32_t gen = (uint32_t)(((uint64_t)handle >> 16) & 0xFFFFFFFFu);
    if (slot_plus_one == 0 || slot_plus_one > JOYEER_UI_MAX_WINDOWS || gen == 0) return false;
    *out_slot = slot_plus_one - 1u;
    *out_gen = gen;
    return true;
}

static JoyeerUiAppleWindow* mac_lookup_locked(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!mac_decode_handle(handle, &slot, &gen)) return NULL;
    if (!g_mac_slots[slot].occupied || g_mac_slots[slot].generation != gen) return NULL;
    return g_mac_slots[slot].window;
}

uint64_t joyeer_ui_monotonic_ns(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

float joyeer_ui_bits_to_f32(uint32_t bits) {
    float v = 0.0f;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static uint32_t mac_modifiers(NSEventModifierFlags flags) {
    uint32_t m = 0;
    if (flags & NSEventModifierFlagShift) m |= JOYEER_UI_MOD_SHIFT;
    if (flags & NSEventModifierFlagControl) m |= JOYEER_UI_MOD_CTRL;
    if (flags & NSEventModifierFlagOption) m |= JOYEER_UI_MOD_ALT;
    if (flags & NSEventModifierFlagCommand) m |= JOYEER_UI_MOD_META;
    return m;
}

static void mac_push_event_locked(
    JoyeerUiAppleWindow* win,
    uint32_t kind, uint32_t modifiers,
    float x, float y, uint32_t a, uint32_t b) {
    if (!win) return;
    JoyeerUiEventRecord rec;
    rec.kind = kind;
    mac_write_u32_le(rec.bytes + 0, kind);
    mac_write_u32_le(rec.bytes + 4, modifiers);
    mac_write_f32_le(rec.bytes + 8, x);
    mac_write_f32_le(rec.bytes + 12, y);
    mac_write_u32_le(rec.bytes + 16, a);
    mac_write_u32_le(rec.bytes + 20, b);
    mac_write_u64_le(rec.bytes + 24, joyeer_ui_monotonic_ns());

    if (win->event_count > 0 &&
        (kind == JOYEER_UI_EVENT_MOUSE_MOVE || kind == JOYEER_UI_EVENT_RESIZED)) {
        uint32_t tail = (win->event_head + win->event_count - 1u) % JOYEER_UI_EVENT_QUEUE_CAP;
        if (win->events[tail].kind == kind) {
            win->events[tail] = rec;
            return;
        }
    }
    if (win->event_count == JOYEER_UI_EVENT_QUEUE_CAP) {
        if (win->events[win->event_head].kind == JOYEER_UI_EVENT_CLOSE_REQUESTED) {
            return;
        }
        win->event_head = (win->event_head + 1u) % JOYEER_UI_EVENT_QUEUE_CAP;
        win->event_count -= 1u;
    }
    uint32_t idx = (win->event_head + win->event_count) % JOYEER_UI_EVENT_QUEUE_CAP;
    win->events[idx] = rec;
    win->event_count += 1u;
}

@interface JoyeerMacWindowDelegate : NSObject <NSWindowDelegate> {
@public
    JoyeerUiAppleWindow* win;
}
@end

@implementation JoyeerMacWindowDelegate
- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_CLOSE_REQUESTED, 0, 0.0f, 0.0f, 0, 0);
    os_unfair_lock_unlock(&g_mac_lock);
    return NO;
}
- (void)windowDidResize:(NSNotification*)notification {
    NSWindow* nswin = (NSWindow*)notification.object;
    NSRect content = nswin.contentView.bounds;
    CGFloat scale = nswin.backingScaleFactor > 0.0 ? nswin.backingScaleFactor : 1.0;
    uint32_t lw = content.size.width > 0.0 ? (uint32_t)llround(content.size.width) : 0u;
    uint32_t lh = content.size.height > 0.0 ? (uint32_t)llround(content.size.height) : 0u;
    uint32_t pw = (uint32_t)llround(content.size.width * scale);
    uint32_t ph = (uint32_t)llround(content.size.height * scale);
    os_unfair_lock_lock(&g_mac_lock);
    if (win) {
        win->logical_width = lw;
        win->logical_height = lh;
        win->physical_width = pw;
        win->physical_height = ph;
        win->dpi_scale = (float)scale;
        mac_push_event_locked(win, JOYEER_UI_EVENT_RESIZED, 0, 0.0f, 0.0f, pw, ph);
    }
    os_unfair_lock_unlock(&g_mac_lock);
}
- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    NSWindow* nswin = (NSWindow*)notification.object;
    NSRect content = nswin.contentView.bounds;
    CGFloat scale = nswin.backingScaleFactor > 0.0 ? nswin.backingScaleFactor : 1.0;
    uint32_t pw = (uint32_t)llround(content.size.width * scale);
    uint32_t ph = (uint32_t)llround(content.size.height * scale);
    os_unfair_lock_lock(&g_mac_lock);
    if (win) {
        win->physical_width = pw;
        win->physical_height = ph;
        win->dpi_scale = (float)scale;
        mac_push_event_locked(win, JOYEER_UI_EVENT_DPI_CHANGED, 0, (float)scale, 0.0f, pw, ph);
    }
    os_unfair_lock_unlock(&g_mac_lock);
}
- (void)windowDidBecomeKey:(NSNotification*)notification {
    (void)notification;
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_FOCUS_CHANGED, 0, 0.0f, 0.0f, 1, 0);
    os_unfair_lock_unlock(&g_mac_lock);
}
- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_FOCUS_CHANGED, 0, 0.0f, 0.0f, 0, 0);
    os_unfair_lock_unlock(&g_mac_lock);
}
@end

@interface JoyeerMacView : NSView {
@public
    JoyeerUiAppleWindow* win;
}
@end

@implementation JoyeerMacView
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (CALayer*)makeBackingLayer { return [CAMetalLayer layer]; }

- (NSPoint)logicalPoint:(NSEvent*)event {
    return [self convertPoint:event.locationInWindow fromView:nil];
}
- (void)mouseMoved:(NSEvent*)event {
    NSPoint p = [self logicalPoint:event];
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_MOUSE_MOVE, mac_modifiers(event.modifierFlags),
        (float)p.x, (float)p.y, 0, 0);
    os_unfair_lock_unlock(&g_mac_lock);
}
- (void)mouseDragged:(NSEvent*)event { [self mouseMoved:event]; }
- (void)mouseDown:(NSEvent*)event {
    NSPoint p = [self logicalPoint:event];
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_MOUSE_DOWN, mac_modifiers(event.modifierFlags),
        (float)p.x, (float)p.y, JOYEER_UI_MOUSE_LEFT, 0);
    os_unfair_lock_unlock(&g_mac_lock);
}
- (void)mouseUp:(NSEvent*)event {
    NSPoint p = [self logicalPoint:event];
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_MOUSE_UP, mac_modifiers(event.modifierFlags),
        (float)p.x, (float)p.y, JOYEER_UI_MOUSE_LEFT, 0);
    os_unfair_lock_unlock(&g_mac_lock);
}
- (void)scrollWheel:(NSEvent*)event {
    float dx = (float)(event.hasPreciseScrollingDeltas ? event.scrollingDeltaX : event.scrollingDeltaX * 16.0);
    float dy = (float)(event.hasPreciseScrollingDeltas ? event.scrollingDeltaY : event.scrollingDeltaY * 16.0);
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_MOUSE_WHEEL, mac_modifiers(event.modifierFlags),
        dx, dy, 0, 0);
    os_unfair_lock_unlock(&g_mac_lock);
}
- (void)keyDown:(NSEvent*)event {
    uint32_t mods = mac_modifiers(event.modifierFlags);
    uint32_t kc = event.keyCode == 53 ? 27u : (uint32_t)event.keyCode;
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_KEY_DOWN, mods, 0.0f, 0.0f, kc, event.isARepeat ? 1u : 0u);
    NSString* chars = event.characters;
    if (chars.length > 0 && !(mods & (JOYEER_UI_MOD_CTRL | JOYEER_UI_MOD_META))) {
        unichar ch = [chars characterAtIndex:0];
        if (ch >= 0x20u && ch != 0x7Fu) {
            mac_push_event_locked(win, JOYEER_UI_EVENT_TEXT_INPUT, mods, 0.0f, 0.0f, (uint32_t)ch, 0);
        }
    }
    os_unfair_lock_unlock(&g_mac_lock);
}
- (void)keyUp:(NSEvent*)event {
    uint32_t kc = event.keyCode == 53 ? 27u : (uint32_t)event.keyCode;
    os_unfair_lock_lock(&g_mac_lock);
    mac_push_event_locked(win, JOYEER_UI_EVENT_KEY_UP, mac_modifiers(event.modifierFlags), 0.0f, 0.0f, kc, 0);
    os_unfair_lock_unlock(&g_mac_lock);
}
@end

int64_t joyeer_ui_window_create(
    const uint8_t* title_utf8, int64_t title_len,
    int32_t logical_width, int32_t logical_height,
    uint32_t flags) {
    if (logical_width <= 0 || logical_height <= 0 || title_len < 0 || (title_len > 0 && !title_utf8)) {
        return 0;
    }

    @autoreleasepool {
        if (!joyeer_ui_internal_metal_acquire()) return 0;

        JoyeerUiAppleWindow* win = (JoyeerUiAppleWindow*)calloc(1, sizeof(JoyeerUiAppleWindow));
        if (!win) {
            joyeer_ui_internal_metal_release();
            return 0;
        }
        win->flags = flags;
        win->logical_width = (uint32_t)logical_width;
        win->logical_height = (uint32_t)logical_height;
        win->dpi_scale = 2.0f;

        if ((flags & JOYEER_UI_WINDOW_HIDDEN) == 0) {
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];

            NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                NSWindowStyleMaskMiniaturizable;
            if (flags & JOYEER_UI_WINDOW_RESIZABLE) style |= NSWindowStyleMaskResizable;

            NSRect frame = NSMakeRect(0, 0, logical_width, logical_height);
            NSWindow* nswin = [[NSWindow alloc] initWithContentRect:frame
                                                          styleMask:style
                                                            backing:NSBackingStoreBuffered
                                                              defer:NO];
            if (!nswin) {
                free(win);
                joyeer_ui_internal_metal_release();
                return 0;
            }
            NSString* nsTitle = (title_utf8 && title_len > 0)
                ? [[[NSString alloc] initWithBytes:title_utf8 length:(NSUInteger)title_len
                                          encoding:NSUTF8StringEncoding] autorelease]
                : @"Joyeer";
            [nswin setTitle:nsTitle ? nsTitle : @"Joyeer"];
            [nswin setAcceptsMouseMovedEvents:YES];

            JoyeerMacView* view = [[JoyeerMacView alloc] initWithFrame:frame];
            view->win = win;
            view.wantsLayer = YES;
            CAMetalLayer* layer = (CAMetalLayer*)view.layer;
            CGFloat scale = nswin.backingScaleFactor > 0.0 ? nswin.backingScaleFactor : 2.0;
            layer.contentsScale = scale;
            win->dpi_scale = (float)scale;

            JoyeerMacWindowDelegate* delegate = [[JoyeerMacWindowDelegate alloc] init];
            delegate->win = win;
            [nswin setDelegate:delegate];
            [nswin setContentView:view];
            [nswin center];
            [nswin makeKeyAndOrderFront:nil];
            [NSApp activateIgnoringOtherApps:YES];

            win->native_window = (void*)nswin;
            win->native_view = (void*)view;
            win->metal_layer = (void*)[layer retain];
        }

        win->physical_width = (uint32_t)llround((double)win->logical_width * (double)win->dpi_scale);
        win->physical_height = (uint32_t)llround((double)win->logical_height * (double)win->dpi_scale);
        if (!joyeer_ui_internal_metal_window_attach(win)) {
            if (win->metal_layer) [(CAMetalLayer*)win->metal_layer release];
            if (win->native_window) [(NSWindow*)win->native_window close];
            free(win);
            joyeer_ui_internal_metal_release();
            return 0;
        }

        os_unfair_lock_lock(&g_mac_lock);
        int64_t handle = 0;
        for (uint32_t i = 0; i < JOYEER_UI_MAX_WINDOWS; ++i) {
            if (!g_mac_slots[i].occupied) {
                uint32_t gen = g_mac_slots[i].generation + 1u;
                if (gen == 0) gen = 1u;
                g_mac_slots[i].generation = gen;
                g_mac_slots[i].occupied = true;
                g_mac_slots[i].window = win;
                win->slot_index = i;
                win->generation = gen;
                handle = mac_encode_handle(i, gen);
                break;
            }
        }
        os_unfair_lock_unlock(&g_mac_lock);

        if (handle == 0) {
            joyeer_ui_internal_metal_window_detach(win);
            if (win->metal_layer) [(CAMetalLayer*)win->metal_layer release];
            if (win->native_window) [(NSWindow*)win->native_window close];
            free(win);
            joyeer_ui_internal_metal_release();
        }
        return handle;
    }
}

void joyeer_ui_window_destroy(int64_t window) {
    uint32_t slot = 0, gen = 0;
    if (!mac_decode_handle(window, &slot, &gen)) return;

    JoyeerUiAppleWindow* victim = NULL;
    os_unfair_lock_lock(&g_mac_lock);
    if (g_mac_slots[slot].occupied && g_mac_slots[slot].generation == gen) {
        victim = g_mac_slots[slot].window;
        g_mac_slots[slot].occupied = false;
        g_mac_slots[slot].window = NULL;
    }
    os_unfair_lock_unlock(&g_mac_lock);

    if (!victim) return;
    @autoreleasepool {
        joyeer_ui_internal_metal_window_detach(victim);
        if (victim->metal_layer) {
            [(CAMetalLayer*)victim->metal_layer release];
            victim->metal_layer = NULL;
        }
        if (victim->native_window) {
            NSWindow* nswin = (NSWindow*)victim->native_window;
            id<NSWindowDelegate> del = nswin.delegate;
            [nswin setDelegate:nil];
            [nswin close];
            [del release];
            [(NSView*)victim->native_view release];
            victim->native_window = NULL;
            victim->native_view = NULL;
        }
        free(victim);
        joyeer_ui_internal_metal_release();
    }
}

int32_t joyeer_ui_window_metrics(int64_t window, uint8_t* out_metrics_20b) {
    if (!out_metrics_20b) return JOYEER_UI_ERR_INVALID_ARGUMENT;
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    if (!win) {
        os_unfair_lock_unlock(&g_mac_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    mac_write_u32_le(out_metrics_20b + 0, win->logical_width);
    mac_write_u32_le(out_metrics_20b + 4, win->logical_height);
    mac_write_u32_le(out_metrics_20b + 8, win->physical_width);
    mac_write_u32_le(out_metrics_20b + 12, win->physical_height);
    mac_write_f32_le(out_metrics_20b + 16, win->dpi_scale);
    os_unfair_lock_unlock(&g_mac_lock);
    return JOYEER_UI_OK;
}

int32_t joyeer_ui_window_safe_area(int64_t window, uint8_t* out_insets_16b) {
    if (!out_insets_16b) return JOYEER_UI_ERR_INVALID_ARGUMENT;
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    if (!win) {
        os_unfair_lock_unlock(&g_mac_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    mac_write_f32_le(out_insets_16b + 0, win->safe_top);
    mac_write_f32_le(out_insets_16b + 4, win->safe_right);
    mac_write_f32_le(out_insets_16b + 8, win->safe_bottom);
    mac_write_f32_le(out_insets_16b + 12, win->safe_left);
    os_unfair_lock_unlock(&g_mac_lock);
    return JOYEER_UI_OK;
}

int32_t joyeer_ui_window_wait_events(int64_t window, int32_t timeout_ms) {
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    if (!win) {
        os_unfair_lock_unlock(&g_mac_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (win->event_count > 0 || win->task_count > 0) {
        os_unfair_lock_unlock(&g_mac_lock);
        return 1;
    }
    const bool hidden = (win->flags & JOYEER_UI_WINDOW_HIDDEN) != 0;
    os_unfair_lock_unlock(&g_mac_lock);

    @autoreleasepool {
        if (hidden) {
            // Headless/hidden test window: wait on CFRunLoop so wake_up's CFRunLoopWakeUp wakes immediately.
            CFTimeInterval secs = (timeout_ms < 0) ? 1e9 : ((double)timeout_ms / 1000.0);
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, secs, true);
        } else {
            NSDate* until = (timeout_ms < 0)
                ? [NSDate distantFuture]
                : (timeout_ms == 0
                    ? [NSDate distantPast]
                    : [NSDate dateWithTimeIntervalSinceNow:(double)timeout_ms / 1000.0]);
            NSEvent* ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                             untilDate:until
                                                inMode:NSDefaultRunLoopMode
                                               dequeue:YES];
            if (ev) {
                [NSApp sendEvent:ev];
                while ((ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                untilDate:[NSDate distantPast]
                                                   inMode:NSDefaultRunLoopMode
                                                  dequeue:YES]) != nil) {
                    [NSApp sendEvent:ev];
                }
            }
        }
    }

    os_unfair_lock_lock(&g_mac_lock);
    win = mac_lookup_locked(window);
    if (!win) {
        os_unfair_lock_unlock(&g_mac_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    int32_t ready = (win->event_count > 0 || win->task_count > 0) ? 1 : 0;
    os_unfair_lock_unlock(&g_mac_lock);
    return ready;
}

int32_t joyeer_ui_window_poll_event(int64_t window, uint8_t* out_event_32b) {
    if (!out_event_32b) return JOYEER_UI_ERR_INVALID_ARGUMENT;
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    if (!win) {
        os_unfair_lock_unlock(&g_mac_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (win->event_count == 0) {
        os_unfair_lock_unlock(&g_mac_lock);
        return 0;
    }
    memcpy(out_event_32b, win->events[win->event_head].bytes, JOYEER_UI_EVENT_BYTES);
    win->event_head = (win->event_head + 1u) % JOYEER_UI_EVENT_QUEUE_CAP;
    win->event_count -= 1u;
    os_unfair_lock_unlock(&g_mac_lock);
    return 1;
}

int32_t joyeer_ui_window_wake_up(int64_t window) {
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    if (!win) {
        os_unfair_lock_unlock(&g_mac_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (!win->wake_pending) {
        win->wake_pending = true;
        mac_push_event_locked(win, JOYEER_UI_EVENT_WAKE_UP, 0, 0.0f, 0.0f, 0, 0);
        win->wake_pending = false;
    }
    const bool hidden = (win->flags & JOYEER_UI_WINDOW_HIDDEN) != 0;
    os_unfair_lock_unlock(&g_mac_lock);

    if (hidden) {
        CFRunLoopStop(CFRunLoopGetMain());
        CFRunLoopWakeUp(CFRunLoopGetMain());
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            NSEvent* wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                               location:NSZeroPoint
                                          modifierFlags:0
                                              timestamp:0
                                           windowNumber:0
                                                context:nil
                                                subtype:0
                                                  data1:0
                                                  data2:0];
            [NSApp postEvent:wake atStart:YES];
        });
    }
    return JOYEER_UI_OK;
}

int32_t joyeer_ui_window_complete_task(int64_t window, int64_t task_id) {
    if (task_id <= 0) return JOYEER_UI_ERR_INVALID_ARGUMENT;
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    if (!win) {
        os_unfair_lock_unlock(&g_mac_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (win->task_count < JOYEER_UI_TASK_QUEUE_CAP) {
        uint32_t idx = (win->task_head + win->task_count) % JOYEER_UI_TASK_QUEUE_CAP;
        win->completed_tasks[idx] = task_id;
        win->task_count += 1u;
    }
    os_unfair_lock_unlock(&g_mac_lock);
    return joyeer_ui_window_wake_up(window);
}

int64_t joyeer_ui_window_poll_completed_task(int64_t window) {
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    if (!win) {
        os_unfair_lock_unlock(&g_mac_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (win->task_count == 0) {
        os_unfair_lock_unlock(&g_mac_lock);
        return 0;
    }
    int64_t id = win->completed_tasks[win->task_head];
    win->task_head = (win->task_head + 1u) % JOYEER_UI_TASK_QUEUE_CAP;
    win->task_count -= 1u;
    os_unfair_lock_unlock(&g_mac_lock);
    return id;
}

int32_t joyeer_ui_atlas_create(
    int64_t window, uint32_t atlas_id,
    uint32_t width, uint32_t height, uint32_t format) {
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    os_unfair_lock_unlock(&g_mac_lock);
    if (!win) return JOYEER_UI_ERR_INVALID_HANDLE;
    return joyeer_ui_internal_atlas_create(atlas_id, width, height, format);
}

int32_t joyeer_ui_atlas_upload(
    int64_t window, uint32_t atlas_id,
    uint32_t x, uint32_t y, uint32_t width, uint32_t height,
    const uint8_t* pixels, int64_t pixels_len) {
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    os_unfair_lock_unlock(&g_mac_lock);
    if (!win) return JOYEER_UI_ERR_INVALID_HANDLE;
    return joyeer_ui_internal_atlas_upload(atlas_id, x, y, width, height, pixels, pixels_len);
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
    os_unfair_lock_lock(&g_mac_lock);
    JoyeerUiAppleWindow* win = mac_lookup_locked(window);
    os_unfair_lock_unlock(&g_mac_lock);
    if (!win) return JOYEER_UI_ERR_INVALID_HANDLE;
    return joyeer_ui_internal_metal_submit(
        win, clear_r, clear_g, clear_b, clear_a,
        quads, quad_count, shadows, shadow_count,
        mono_sprites, mono_count, poly_sprites, poly_count);
}

#endif /* defined(__APPLE__) && !TARGET_OS_IPHONE */
