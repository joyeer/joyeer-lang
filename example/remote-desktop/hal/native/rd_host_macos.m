#if defined(__APPLE__) && !TARGET_OS_IPHONE

@import Foundation;
@import AppKit;
@import CoreGraphics;
@import CoreMedia;
@import CoreVideo;
@import VideoToolbox;
@import ScreenCaptureKit;
@import IOSurface;

#include "rd_host_native.h"

#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#define RD_HOST_MAX_SESSIONS 16u
#define RD_HOST_QUEUE_CAP 3u
// Keep cursors <= 60x60 so 32bpp BGRA + 1bpp AND stays under RDP Fast-Path 16,383B limit
// while supporting HiDPI (e.g. 200% Windows scaling via CAPSTYPE_LARGE_POINTER 96x96).
#define RD_HOST_MAX_CURSOR_DIM 60u

static CGRect rd_compute_aspect_fit_rect(CGRect display_bounds, uint32_t out_w, uint32_t out_h) {
    double bw = display_bounds.size.width;
    double bh = display_bounds.size.height;
    if (bw <= 0.0 || bh <= 0.0 || out_w == 0u || out_h == 0u) {
        return CGRectMake(0.0, 0.0, (double)out_w, (double)out_h);
    }
    double sx = (double)out_w / bw;
    double sy = (double)out_h / bh;
    double scale = (sx < sy) ? sx : sy;
    double rw = bw * scale;
    double rh = bh * scale;
    double rx = ((double)out_w - rw) * 0.5;
    double ry = ((double)out_h - rh) * 0.5;
    return CGRectMake(rx, ry, rw, rh);
}

static inline void rd_write_u16_le(uint8_t* dst, uint16_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void rd_write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void rd_write_u64_le(uint8_t* dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        dst[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
    }
}

static inline uint32_t rd_read_u32_be(const uint8_t* src) {
    return ((uint32_t)src[0] << 24) |
           ((uint32_t)src[1] << 16) |
           ((uint32_t)src[2] << 8) |
           (uint32_t)src[3];
}

typedef struct RdEncodedFrameItem {
    uint32_t width;
    uint32_t height;
    uint32_t flags;
    uint32_t codec;
    uint64_t capture_ts_ns;
    uint8_t* bytes;
    size_t length;
} RdEncodedFrameItem;

@class RdStreamDelegate;

typedef struct RdHostSession {
    atomic_uint ref_count;
    pthread_mutex_t lock;
    pthread_cond_t frame_cond;
    bool closing;
    bool capturing;

    uint32_t logical_width;
    uint32_t logical_height;
    uint32_t pixel_width;
    uint32_t pixel_height;
    uint32_t dpi_scale_milli;
    uint32_t fps;
    uint32_t bitrate_bps;
    uint32_t codec;
    uint32_t flags;

    bool force_next_idr;
    uint64_t frame_counter;
    double cursor_x;
    double cursor_y;
    uint32_t mouse_buttons_down;

    VTCompressionSessionRef encoder;
    SCStream* stream;
    RdStreamDelegate* delegate;
    dispatch_queue_t capture_queue;

    // Optional CGVirtualDisplay (retained via CFRetain/objc retain when active).
    id virtual_display;
    CGDirectDisplayID target_display_id;

    // Last captured CVPixelBufferRef so an on-demand IDR can be encoded immediately
    // even when the macOS screen is static and ScreenCaptureKit is idle.
    CVPixelBufferRef last_pixel_buffer;

    // Bounded ring queue of Annex-B encoded frames.
    RdEncodedFrameItem queue[RD_HOST_QUEUE_CAP];
    uint32_t queue_head;
    uint32_t queue_count;
} RdHostSession;

typedef struct RdHostSlot {
    uint32_t generation;
    bool occupied;
    RdHostSession* session;
} RdHostSlot;

static os_unfair_lock g_host_table_lock = OS_UNFAIR_LOCK_INIT;
static RdHostSlot g_host_slots[RD_HOST_MAX_SESSIONS];

static int64_t rd_encode_handle(uint32_t slot, uint32_t gen) {
    return ((int64_t)gen << 16) | (int64_t)(slot + 1u);
}

static bool rd_decode_handle(int64_t handle, uint32_t* out_slot, uint32_t* out_gen) {
    if (handle <= 0) return false;
    uint32_t slot_plus_one = (uint32_t)(handle & 0xFFFF);
    uint32_t gen = (uint32_t)(((uint64_t)handle >> 16) & 0xFFFFFFFFu);
    if (slot_plus_one == 0 || slot_plus_one > RD_HOST_MAX_SESSIONS || gen == 0) return false;
    *out_slot = slot_plus_one - 1u;
    *out_gen = gen;
    return true;
}

static void rd_free_queue_item(RdEncodedFrameItem* item);

static void rd_release_session(RdHostSession* s) {
    if (s == NULL) return;
    if (atomic_fetch_sub_explicit(&s->ref_count, 1u, memory_order_acq_rel) == 1u) {
        if (s->virtual_display != nil) {
            [s->virtual_display release];
            s->virtual_display = nil;
        }
        if (s->capture_queue != NULL) {
            dispatch_release(s->capture_queue);
            s->capture_queue = NULL;
        }
        if (s->last_pixel_buffer != NULL) {
            CVPixelBufferRelease(s->last_pixel_buffer);
            s->last_pixel_buffer = NULL;
        }
        for (uint32_t i = 0; i < RD_HOST_QUEUE_CAP; ++i) {
            rd_free_queue_item(&s->queue[i]);
        }
        pthread_cond_destroy(&s->frame_cond);
        pthread_mutex_destroy(&s->lock);
        free(s);
    }
}

static RdHostSession* rd_acquire_session(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!rd_decode_handle(handle, &slot, &gen)) return NULL;
    os_unfair_lock_lock(&g_host_table_lock);
    RdHostSession* s = NULL;
    if (g_host_slots[slot].occupied && g_host_slots[slot].generation == gen) {
        s = g_host_slots[slot].session;
        if (s != NULL) {
            atomic_fetch_add_explicit(&s->ref_count, 1u, memory_order_relaxed);
        }
    }
    os_unfair_lock_unlock(&g_host_table_lock);
    return s;
}

static void rd_free_queue_item(RdEncodedFrameItem* item) {
    if (item->bytes != NULL) {
        free(item->bytes);
        item->bytes = NULL;
    }
    item->length = 0;
}

static void rd_queue_push_locked(RdHostSession* s, RdEncodedFrameItem item) {
    if (s->queue_count == RD_HOST_QUEUE_CAP) {
        // Drop oldest frame to keep end-to-end streaming latency bounded.
        rd_free_queue_item(&s->queue[s->queue_head]);
        s->queue_head = (s->queue_head + 1u) % RD_HOST_QUEUE_CAP;
        s->queue_count -= 1u;
    }
    uint32_t tail = (s->queue_head + s->queue_count) % RD_HOST_QUEUE_CAP;
    s->queue[tail] = item;
    s->queue_count += 1u;
    pthread_cond_signal(&s->frame_cond);
}

static bool rd_append_start_code_and_nal(
    uint8_t** buf,
    size_t* len,
    size_t* cap,
    const uint8_t* nal,
    size_t nal_len) {
    size_t needed = *len + 4u + nal_len;
    if (needed > *cap) {
        size_t new_cap = *cap == 0 ? 16384u : *cap;
        while (new_cap < needed) new_cap *= 2u;
        uint8_t* resized = (uint8_t*)realloc(*buf, new_cap);
        if (resized == NULL) return false;
        *buf = resized;
        *cap = new_cap;
    }
    static const uint8_t start_code[4] = {0x00, 0x00, 0x00, 0x01};
    memcpy(*buf + *len, start_code, 4u);
    *len += 4u;
    if (nal_len > 0) {
        memcpy(*buf + *len, nal, nal_len);
        *len += nal_len;
    }
    return true;
}

static bool rd_is_keyframe_sample(CMSampleBufferRef sample_buffer) {
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample_buffer, false);
    if (attachments == NULL || CFArrayGetCount(attachments) == 0) return true;
    CFDictionaryRef dict = (CFDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);
    if (dict == NULL) return true;
    CFBooleanRef not_sync = (CFBooleanRef)CFDictionaryGetValue(dict, kCMSampleAttachmentKey_NotSync);
    if (not_sync == NULL) return true;
    return !CFBooleanGetValue(not_sync);
}

static void rd_vt_output_callback(
    void* output_callback_ref_con,
    void* source_frame_ref_con,
    OSStatus status,
    VTEncodeInfoFlags info_flags,
    CMSampleBufferRef sample_buffer) {
    (void)info_flags;
    RdHostSession* s = (RdHostSession*)output_callback_ref_con;
    uint64_t capture_ts_ns = (uint64_t)(uintptr_t)source_frame_ref_con;
    if (s == NULL) return;
    if (status != noErr || sample_buffer == NULL) {
        fprintf(stderr, "[rd-host-hal] VT output callback error: status=%d sample=%p\n",
                (int)status, (void*)sample_buffer);
        fflush(stderr);
        return;
    }
    if (!CMSampleBufferDataIsReady(sample_buffer)) return;

    bool keyframe = rd_is_keyframe_sample(sample_buffer);
    CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sample_buffer);
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample_buffer);
    if (fmt == NULL || block == NULL) return;

    uint8_t* out_buf = NULL;
    size_t out_len = 0;
    size_t out_cap = 0;

    // Prepend parameter sets (SPS/PPS for H.264; VPS/SPS/PPS for HEVC) on every keyframe.
    int nal_len_field_bytes = 4;
    if (s->codec == RD_CODEC_HEVC) {
        size_t param_count = 0;
        CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, 0, NULL, NULL, &param_count, &nal_len_field_bytes);
        if (keyframe) {
            for (size_t i = 0; i < param_count; ++i) {
                const uint8_t* pset = NULL;
                size_t pset_size = 0;
                if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, i, &pset, &pset_size, NULL, NULL) == noErr &&
                    pset != NULL && pset_size > 0) {
                    if (!rd_append_start_code_and_nal(&out_buf, &out_len, &out_cap, pset, pset_size)) {
                        free(out_buf);
                        return;
                    }
                }
            }
        }
    } else {
        size_t param_count = 0;
        CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, NULL, NULL, &param_count, &nal_len_field_bytes);
        if (keyframe) {
            for (size_t i = 0; i < param_count; ++i) {
                const uint8_t* pset = NULL;
                size_t pset_size = 0;
                if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, i, &pset, &pset_size, NULL, NULL) == noErr &&
                    pset != NULL && pset_size > 0) {
                    if (!rd_append_start_code_and_nal(&out_buf, &out_len, &out_cap, pset, pset_size)) {
                        free(out_buf);
                        return;
                    }
                }
            }
        }
    }

    size_t total_len = 0;
    char* data_ptr = NULL;
    uint8_t* contiguous = NULL;
    OSStatus bb_status = CMBlockBufferGetDataPointer(block, 0, NULL, &total_len, &data_ptr);
    const uint8_t* src = NULL;
    if (bb_status == kCMBlockBufferNoErr && data_ptr != NULL && CMBlockBufferIsRangeContiguous(block, 0, total_len)) {
        src = (const uint8_t*)data_ptr;
    } else {
        total_len = CMBlockBufferGetDataLength(block);
        if (total_len == 0) {
            free(out_buf);
            return;
        }
        contiguous = (uint8_t*)malloc(total_len);
        if (contiguous == NULL) {
            free(out_buf);
            return;
        }
        if (CMBlockBufferCopyDataBytes(block, 0, total_len, contiguous) != kCMBlockBufferNoErr) {
            free(contiguous);
            free(out_buf);
            return;
        }
        src = contiguous;
    }

    size_t offset = 0;
    size_t len_bytes = (nal_len_field_bytes == 2 || nal_len_field_bytes == 4) ? (size_t)nal_len_field_bytes : 4u;
    while (offset + len_bytes <= total_len) {
        uint32_t nal_len = 0;
        if (len_bytes == 4u) {
            nal_len = rd_read_u32_be(src + offset);
        } else {
            nal_len = ((uint32_t)src[offset] << 8) | (uint32_t)src[offset + 1];
        }
        offset += len_bytes;
        if (nal_len == 0 || offset + nal_len > total_len) break;
        if (!rd_append_start_code_and_nal(&out_buf, &out_len, &out_cap, src + offset, nal_len)) {
            free(contiguous);
            free(out_buf);
            return;
        }
        offset += nal_len;
    }
    free(contiguous);

    if (out_buf == NULL || out_len == 0) {
        free(out_buf);
        return;
    }

    pthread_mutex_lock(&s->lock);
    if (s->closing) {
        pthread_mutex_unlock(&s->lock);
        free(out_buf);
        return;
    }
    RdEncodedFrameItem item;
    item.width = s->pixel_width;
    item.height = s->pixel_height;
    item.flags = keyframe ? RD_HOST_FRAME_FLAG_KEYFRAME : 0u;
    item.codec = s->codec;
    item.capture_ts_ns = capture_ts_ns;
    item.bytes = out_buf;
    item.length = out_len;
    if (s->frame_counter <= 5u) {
        fprintf(stderr, "[rd-host-hal] VT encoded frame #%llu keyframe=%d bytes=%zu (%ux%u)\n",
                (unsigned long long)s->frame_counter, keyframe ? 1 : 0, out_len,
                s->pixel_width, s->pixel_height);
        fflush(stderr);
    }
    rd_queue_push_locked(s, item);
    pthread_mutex_unlock(&s->lock);
}

// Creates a new VideoToolbox encoder outside s->lock to prevent AB-BA deadlock
// with rd_vt_output_callback during VTCompressionSessionInvalidate.
static VTCompressionSessionRef rd_build_encoder(
    RdHostSession* s,
    uint32_t pixel_width,
    uint32_t pixel_height,
    uint32_t fps,
    uint32_t bitrate_bps,
    uint32_t codec) {
    CMVideoCodecType vt_codec = (codec == RD_CODEC_HEVC) ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264;
    CFMutableDictionaryRef encoder_spec = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(encoder_spec, kVTVideoEncoderSpecification_EnableLowLatencyRateControl, kCFBooleanTrue);

    VTCompressionSessionRef enc = NULL;
    OSStatus status = VTCompressionSessionCreate(
        kCFAllocatorDefault,
        (int32_t)pixel_width,
        (int32_t)pixel_height,
        vt_codec,
        encoder_spec,
        NULL,
        NULL,
        rd_vt_output_callback,
        s,
        &enc);
    CFRelease(encoder_spec);
    if (status != noErr || enc == NULL) {
        // Fallback without low-latency spec key on older/virtualized runners.
        status = VTCompressionSessionCreate(
            kCFAllocatorDefault,
            (int32_t)pixel_width,
            (int32_t)pixel_height,
            vt_codec,
            NULL,
            NULL,
            NULL,
            rd_vt_output_callback,
            s,
            &enc);
        if (status != noErr || enc == NULL) return NULL;
    }

    VTSessionSetProperty(enc, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    VTSessionSetProperty(enc, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);

    int32_t fps_i32 = (int32_t)(fps > 0 ? fps : 60u);
    CFNumberRef fps_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fps_i32);
    VTSessionSetProperty(enc, kVTCompressionPropertyKey_ExpectedFrameRate, fps_num);
    CFRelease(fps_num);

    int32_t gop = fps_i32 * 2;
    CFNumberRef gop_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &gop);
    VTSessionSetProperty(enc, kVTCompressionPropertyKey_MaxKeyFrameInterval, gop_num);
    CFRelease(gop_num);

    int32_t bitrate = (int32_t)(bitrate_bps > 0 ? bitrate_bps : 12000000u);
    CFNumberRef br_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &bitrate);
    VTSessionSetProperty(enc, kVTCompressionPropertyKey_AverageBitRate, br_num);
    CFRelease(br_num);

    if (codec == RD_CODEC_H264) {
        VTSessionSetProperty(enc, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_High_AutoLevel);
    } else {
        VTSessionSetProperty(enc, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_HEVC_Main_AutoLevel);
    }

    VTCompressionSessionPrepareToEncodeFrames(enc);
    return enc;
}

static bool rd_encode_pixel_buffer(RdHostSession* s, CVPixelBufferRef pb, uint64_t capture_ts_ns, bool force_idr) {
    pthread_mutex_lock(&s->lock);
    if (s->closing || s->encoder == NULL) {
        pthread_mutex_unlock(&s->lock);
        return false;
    }
    VTCompressionSessionRef enc = s->encoder;
    CFRetain(enc);
    bool do_idr = force_idr || s->force_next_idr;
    s->force_next_idr = false;
    uint64_t frame_num = s->frame_counter++;
    uint32_t fps = s->fps > 0 ? s->fps : 60u;
    pthread_mutex_unlock(&s->lock);

    CMTime pts = CMTimeMake((int64_t)frame_num, (int32_t)fps);
    CMTime duration = CMTimeMake(1, (int32_t)fps);
    CFMutableDictionaryRef frame_props = NULL;
    if (do_idr) {
        frame_props = CFDictionaryCreateMutable(
            kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFDictionarySetValue(frame_props, kVTEncodeFrameOptionKey_ForceKeyFrame, kCFBooleanTrue);
    }

    VTEncodeInfoFlags flags_out = 0;
    OSStatus status = VTCompressionSessionEncodeFrame(
        enc,
        pb,
        pts,
        duration,
        frame_props,
        (void*)(uintptr_t)capture_ts_ns,
        &flags_out);
    if (frame_props != NULL) CFRelease(frame_props);
    CFRelease(enc);
    return status == noErr;
}

@interface RdStreamDelegate : NSObject <SCStreamOutput, SCStreamDelegate> {
@public
    RdHostSession* _session;
}
@end

@implementation RdStreamDelegate
- (void)stream:(SCStream*)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
    ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeScreen || _session == NULL) return;
    CVImageBufferRef image_buf = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (image_buf == NULL) return;
    pthread_mutex_lock(&_session->lock);
    if (!_session->closing) {
        if (_session->last_pixel_buffer != NULL) {
            CVPixelBufferRelease(_session->last_pixel_buffer);
        }
        _session->last_pixel_buffer = (CVPixelBufferRef)CVPixelBufferRetain(image_buf);
    }
    pthread_mutex_unlock(&_session->lock);
    uint64_t now_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    rd_encode_pixel_buffer(_session, image_buf, now_ns, false);
}

- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    (void)stream;
    if (error != nil) {
        fprintf(stderr, "[rd-host-hal] SCStream stopped with error: %s\n",
                [[error localizedDescription] UTF8String]);
        fflush(stderr);
    }
}
@end

// Best-effort runtime CGVirtualDisplay creation/update (Phase 3 dynamic HiDPI).
static bool rd_setup_or_update_virtual_display_locked(RdHostSession* s) {
    if ((s->flags & RD_HOST_FLAG_USE_VIRTUAL_DISPLAY) == 0u) return false;
    @autoreleasepool {
        Class desc_cls = NSClassFromString(@"CGVirtualDisplayDescriptor");
        Class disp_cls = NSClassFromString(@"CGVirtualDisplay");
        Class mode_cls = NSClassFromString(@"CGVirtualDisplayMode");
        Class settings_cls = NSClassFromString(@"CGVirtualDisplaySettings");
        if (!desc_cls || !disp_cls || !mode_cls || !settings_cls) return false;

        bool hidpi = s->dpi_scale_milli >= 1500u;
        uint32_t mode_w = hidpi ? s->logical_width : s->pixel_width;
        uint32_t mode_h = hidpi ? s->logical_height : s->pixel_height;

        id mode = ((id(*)(id, SEL, unsigned int, unsigned int, double))objc_msgSend)(
            [mode_cls alloc],
            sel_registerName("initWithWidth:height:refreshRate:"),
            mode_w,
            mode_h,
            (double)(s->fps > 0 ? s->fps : 60u));
        if (!mode) return false;

        id settings = [[settings_cls alloc] init];
        [settings setValue:[NSNumber numberWithUnsignedInt:(hidpi ? 1u : 0u)] forKey:@"hiDPI"];
        [settings setValue:@[mode] forKey:@"modes"];

        if (s->virtual_display == nil) {
            id desc = [[desc_cls alloc] init];
            [desc setValue:@"Joyeer Remote Display" forKey:@"name"];
            [desc setValue:[NSNumber numberWithUnsignedInt:7680u] forKey:@"maxPixelsWide"];
            [desc setValue:[NSNumber numberWithUnsignedInt:4320u] forKey:@"maxPixelsHigh"];
            [desc setValue:[NSNumber numberWithUnsignedInt:0x1E6Du] forKey:@"vendorID"];
            [desc setValue:[NSNumber numberWithUnsignedInt:0x4A52u] forKey:@"productID"];
            [desc setValue:[NSNumber numberWithUnsignedInt:1u] forKey:@"serialNum"];
            NSSize phys_mm = NSMakeSize(600.0, 340.0);
            [desc setValue:[NSValue valueWithSize:phys_mm] forKey:@"sizeInMillimeters"];

            id disp = ((id(*)(id, SEL, id))objc_msgSend)(
                [disp_cls alloc],
                sel_registerName("initWithDescriptor:"),
                desc);
            [desc release];
            if (!disp) {
                [settings release];
                [mode release];
                return false;
            }
            s->virtual_display = disp;
            NSNumber* did = [disp valueForKey:@"displayID"];
            if (did != nil) {
                s->target_display_id = (CGDirectDisplayID)[did unsignedIntValue];
            }
        }

        BOOL applied = ((BOOL(*)(id, SEL, id))objc_msgSend)(
            s->virtual_display,
            sel_registerName("applySettings:"),
            settings);
        [settings release];
        [mode release];
        return applied ? true : false;
    }
}

static void rd_compute_pixel_dims(
    uint32_t logical_w,
    uint32_t logical_h,
    uint32_t dpi_scale_milli,
    uint32_t* out_px_w,
    uint32_t* out_px_h) {
    uint64_t scale = dpi_scale_milli >= 500u ? dpi_scale_milli : 1000u;
    if (scale > 3000u) scale = 3000u;
    uint32_t pw = (uint32_t)(((uint64_t)logical_w * scale + 500u) / 1000u);
    uint32_t ph = (uint32_t)(((uint64_t)logical_h * scale + 500u) / 1000u);
    if (pw < 320u) pw = 320u;
    if (ph < 240u) ph = 240u;
    if (pw > 7680u) pw = 7680u;
    if (ph > 4320u) ph = 4320u;
    pw &= ~1u;
    ph &= ~1u;
    *out_px_w = pw;
    *out_px_h = ph;
}

int64_t joyeer_rd_host_create(
    uint32_t width,
    uint32_t height,
    uint32_t dpi_scale_milli,
    uint32_t fps,
    uint32_t bitrate_bps,
    uint32_t codec,
    uint32_t flags) {
    if (width < 320u || height < 240u || width > 7680u || height > 4320u) {
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }
    if (codec != RD_CODEC_H264 && codec != RD_CODEC_HEVC) {
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }
    if (fps == 0u || fps > 240u) fps = 60u;
    if (bitrate_bps < 500000u) bitrate_bps = 12000000u;

    RdHostSession* s = (RdHostSession*)calloc(1, sizeof(RdHostSession));
    if (s == NULL) return RD_HOST_ERR_PLATFORM;

    atomic_init(&s->ref_count, 1u);
    pthread_mutex_init(&s->lock, NULL);
    pthread_cond_init(&s->frame_cond, NULL);
    s->logical_width = width & ~1u;
    s->logical_height = height & ~1u;
    s->dpi_scale_milli = dpi_scale_milli >= 500u ? dpi_scale_milli : 1000u;
    rd_compute_pixel_dims(s->logical_width, s->logical_height, s->dpi_scale_milli,
                          &s->pixel_width, &s->pixel_height);
    s->fps = fps;
    s->bitrate_bps = bitrate_bps;
    s->codec = codec;
    s->flags = flags;
    s->target_display_id = CGMainDisplayID();
    s->capture_queue = dispatch_queue_create("org.joyeer.rd.capture", DISPATCH_QUEUE_SERIAL);

    pthread_mutex_lock(&s->lock);
    rd_setup_or_update_virtual_display_locked(s);
    uint32_t px_w = s->pixel_width;
    uint32_t px_h = s->pixel_height;
    pthread_mutex_unlock(&s->lock);

    VTCompressionSessionRef enc = rd_build_encoder(s, px_w, px_h, s->fps, s->bitrate_bps, s->codec);
    if (enc == NULL) {
        rd_release_session(s);
        return RD_HOST_ERR_PLATFORM;
    }
    s->encoder = enc;
    s->force_next_idr = true;

    os_unfair_lock_lock(&g_host_table_lock);
    int64_t handle = RD_HOST_ERR_PLATFORM;
    for (uint32_t i = 0; i < RD_HOST_MAX_SESSIONS; ++i) {
        if (!g_host_slots[i].occupied) {
            g_host_slots[i].generation += 1u;
            if (g_host_slots[i].generation == 0u) g_host_slots[i].generation = 1u;
            g_host_slots[i].occupied = true;
            g_host_slots[i].session = s;
            handle = rd_encode_handle(i, g_host_slots[i].generation);
            break;
        }
    }
    os_unfair_lock_unlock(&g_host_table_lock);

    if (handle <= 0) {
        VTCompressionSessionInvalidate(s->encoder);
        CFRelease(s->encoder);
        s->encoder = NULL;
        rd_release_session(s);
    }
    return handle;
}

int32_t joyeer_rd_host_start_capture(int64_t handle) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;
    if ((s->flags & RD_HOST_FLAG_SYNTHETIC_ONLY) != 0u) {
        rd_release_session(s);
        return RD_HOST_OK;
    }

    int32_t result = RD_HOST_OK;
    @autoreleasepool {
        pthread_mutex_lock(&s->lock);
        if (s->capturing || s->closing) {
            pthread_mutex_unlock(&s->lock);
            rd_release_session(s);
            return s->closing ? RD_HOST_ERR_INVALID_HANDLE : RD_HOST_OK;
        }
        CGDirectDisplayID wanted_display = s->target_display_id;
        uint32_t px_w = s->pixel_width;
        uint32_t px_h = s->pixel_height;
        uint32_t fps = s->fps;
        bool hide_cursor = (s->flags & RD_HOST_FLAG_HIDE_CURSOR) != 0u;
        pthread_mutex_unlock(&s->lock);

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        __block SCShareableContent* content_out = nil;
        __block NSError* content_err = nil;
        [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                   onScreenWindowsOnly:YES
                                                     completionHandler:^(SCShareableContent* content, NSError* error) {
            content_out = [content retain];
            content_err = [error retain];
            dispatch_semaphore_signal(sem);
        }];
        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC)));
        dispatch_release(sem);

        if (content_err != nil || content_out == nil || content_out.displays.count == 0) {
            [content_out release];
            [content_err release];
            rd_release_session(s);
            return RD_HOST_ERR_PERMISSION;
        }

        SCDisplay* target = content_out.displays[0];
        for (SCDisplay* disp in content_out.displays) {
            if (disp.displayID == wanted_display) {
                target = disp;
                break;
            }
        }

        SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:target excludingWindows:@[]];
        SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
        config.width = px_w;
        config.height = px_h;
        config.scalesToFit = YES;
        config.destinationRect = rd_compute_aspect_fit_rect(CGDisplayBounds(target.displayID), px_w, px_h);
        config.minimumFrameInterval = CMTimeMake(1, (int32_t)fps);
        config.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
        config.showsCursor = hide_cursor ? NO : YES;
        config.queueDepth = 3;

        pthread_mutex_lock(&s->lock);
        s->target_display_id = target.displayID;
        pthread_mutex_unlock(&s->lock);

        RdStreamDelegate* del = [[RdStreamDelegate alloc] init];
        del->_session = s;

        SCStream* stream = [[SCStream alloc] initWithFilter:filter configuration:config delegate:del];
        NSError* add_err = nil;
        BOOL added = [stream addStreamOutput:del
                                        type:SCStreamOutputTypeScreen
                          sampleHandlerQueue:s->capture_queue
                                       error:&add_err];
        [config release];
        [filter release];
        [content_out release];
        [content_err release];
        if (!added) {
            [stream release];
            [del release];
            rd_release_session(s);
            return RD_HOST_ERR_PLATFORM;
        }

        dispatch_semaphore_t start_sem = dispatch_semaphore_create(0);
        __block NSError* start_err = nil;
        [stream startCaptureWithCompletionHandler:^(NSError* error) {
            start_err = [error retain];
            dispatch_semaphore_signal(start_sem);
        }];
        dispatch_semaphore_wait(start_sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC)));
        dispatch_release(start_sem);

        if (start_err != nil) {
            [start_err release];
            [stream release];
            [del release];
            rd_release_session(s);
            return RD_HOST_ERR_PERMISSION;
        }

        pthread_mutex_lock(&s->lock);
        if (s->closing) {
            pthread_mutex_unlock(&s->lock);
            dispatch_semaphore_t stop_sem = dispatch_semaphore_create(0);
            [stream stopCaptureWithCompletionHandler:^(NSError* error) {
                (void)error;
                dispatch_semaphore_signal(stop_sem);
            }];
            dispatch_semaphore_wait(stop_sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3 * NSEC_PER_SEC)));
            dispatch_release(stop_sem);
            dispatch_sync(s->capture_queue, ^{ del->_session = NULL; });
            [stream release];
            [del release];
            result = RD_HOST_ERR_INVALID_HANDLE;
        } else {
            s->stream = stream;
            s->delegate = del;
            s->capturing = true;
            pthread_mutex_unlock(&s->lock);
        }
    }
    rd_release_session(s);
    return result;
}

int32_t joyeer_rd_host_stop_capture(int64_t handle) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    @autoreleasepool {
        pthread_mutex_lock(&s->lock);
        SCStream* stream = s->stream;
        RdStreamDelegate* del = s->delegate;
        s->stream = nil;
        s->delegate = nil;
        s->capturing = false;
        pthread_mutex_unlock(&s->lock);

        if (stream != nil) {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [stream stopCaptureWithCompletionHandler:^(NSError* error) {
                (void)error;
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3 * NSEC_PER_SEC)));
            dispatch_release(sem);
            [stream release];
        }
        if (del != nil) {
            dispatch_sync(s->capture_queue, ^{ del->_session = NULL; });
            [del release];
        }
    }
    rd_release_session(s);
    return RD_HOST_OK;
}

void joyeer_rd_host_destroy(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!rd_decode_handle(handle, &slot, &gen)) return;

    os_unfair_lock_lock(&g_host_table_lock);
    RdHostSession* s = NULL;
    if (g_host_slots[slot].occupied && g_host_slots[slot].generation == gen) {
        s = g_host_slots[slot].session;
        g_host_slots[slot].occupied = false;
        g_host_slots[slot].session = NULL;
    }
    os_unfair_lock_unlock(&g_host_table_lock);
    if (s == NULL) return;

    @autoreleasepool {
        pthread_mutex_lock(&s->lock);
        s->closing = true;
        SCStream* stream = s->stream;
        RdStreamDelegate* del = s->delegate;
        s->stream = nil;
        s->delegate = nil;
        s->capturing = false;
        VTCompressionSessionRef enc = s->encoder;
        s->encoder = NULL;
        pthread_cond_broadcast(&s->frame_cond);
        pthread_mutex_unlock(&s->lock);

        if (stream != nil) {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [stream stopCaptureWithCompletionHandler:^(NSError* error) {
                (void)error;
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3 * NSEC_PER_SEC)));
            dispatch_release(sem);
            [stream release];
        }
        if (del != nil) {
            // Drain any in-flight ScreenCaptureKit callback on capture_queue before detaching.
            dispatch_sync(s->capture_queue, ^{ del->_session = NULL; });
            [del release];
        }
        if (enc != NULL) {
            VTCompressionSessionCompleteFrames(enc, kCMTimeInvalid);
            VTCompressionSessionInvalidate(enc);
            CFRelease(enc);
        }
        rd_release_session(s);
    }
}

int32_t joyeer_rd_host_encode_synthetic_frame(
    int64_t handle,
    uint32_t frame_index,
    uint64_t capture_ts_ns,
    bool force_keyframe) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    pthread_mutex_lock(&s->lock);
    uint32_t w = s->pixel_width;
    uint32_t h = s->pixel_height;
    VTCompressionSessionRef enc = s->encoder;
    if (enc != NULL) CFRetain(enc);
    pthread_mutex_unlock(&s->lock);
    if (enc == NULL) {
        rd_release_session(s);
        return RD_HOST_ERR_PLATFORM;
    }

    // Allocate an IOSurface-backed NV12 pixel buffer matching ScreenCaptureKit's format.
    CFMutableDictionaryRef io_props = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(attrs, kCVPixelBufferIOSurfacePropertiesKey, io_props);
    CFRelease(io_props);

    CVPixelBufferRef pb = NULL;
    CVReturn cv_ret = CVPixelBufferCreate(
        kCFAllocatorDefault,
        w,
        h,
        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
        attrs,
        &pb);
    CFRelease(attrs);
    if (cv_ret != kCVReturnSuccess || pb == NULL) {
        CFRelease(enc);
        rd_release_session(s);
        return RD_HOST_ERR_PLATFORM;
    }

    CVPixelBufferLockBaseAddress(pb, 0);
    uint8_t* y_plane = (uint8_t*)CVPixelBufferGetBaseAddressOfPlane(pb, 0);
    size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    uint8_t* uv_plane = (uint8_t*)CVPixelBufferGetBaseAddressOfPlane(pb, 1);
    size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);

    // Draw vertical color bars + moving high-contrast tile across the center region
    // so hardware encoder motion vectors and decoded luma checksums vary every frame.
    uint32_t box_x = (w / 4u) + ((frame_index * 28u) % (w > 256u ? (w / 2u) - 64u : 1u));
    uint32_t box_y = (h / 4u) + ((frame_index * 16u) % (h > 256u ? (h / 2u) - 64u : 1u));
    for (uint32_t y = 0; y < h; ++y) {
        uint8_t* row = y_plane + (size_t)y * y_stride;
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t luma = (uint8_t)(40u + ((x * 160u) / w));
            if (x >= box_x && x < box_x + 64u && y >= box_y && y < box_y + 64u) {
                luma = 220u;
            }
            row[x] = luma;
        }
    }
    uint32_t uv_h = h / 2u;
    for (uint32_t y = 0; y < uv_h; ++y) {
        uint8_t* row = uv_plane + (size_t)y * uv_stride;
        uint8_t u_val = (uint8_t)(96u + ((frame_index * 3u + y) & 63u));
        uint8_t v_val = (uint8_t)(160u - ((frame_index * 3u + y) & 63u));
        for (uint32_t x = 0; x < w; x += 2u) {
            row[x] = u_val;
            row[x + 1u] = v_val;
        }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);

    bool ok = rd_encode_pixel_buffer(s, pb, capture_ts_ns, force_keyframe);
    if (ok) {
        VTCompressionSessionCompleteFrames(enc, kCMTimeInvalid);
    }
    CVPixelBufferRelease(pb);
    CFRelease(enc);
    rd_release_session(s);
    return ok ? RD_HOST_OK : RD_HOST_ERR_PLATFORM;
}

int32_t joyeer_rd_host_poll_encoded_frame(
    int64_t handle,
    int32_t timeout_ms,
    uint8_t* out_meta_24b,
    uint8_t* out_bytes,
    int32_t out_cap) {
    if (out_meta_24b == NULL || out_bytes == NULL || out_cap <= 0 || timeout_ms < 0) {
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    pthread_mutex_lock(&s->lock);
    if (s->queue_count == 0u && !s->closing && timeout_ms > 0) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        struct timespec ts;
        int64_t total_usec = (int64_t)tv.tv_usec + (int64_t)timeout_ms * 1000LL;
        ts.tv_sec = tv.tv_sec + (time_t)(total_usec / 1000000LL);
        ts.tv_nsec = (long)((total_usec % 1000000LL) * 1000LL);
        while (s->queue_count == 0u && !s->closing) {
            int rc = pthread_cond_timedwait(&s->frame_cond, &s->lock, &ts);
            if (rc == ETIMEDOUT) break;
        }
    }

    if (s->queue_count == 0u) {
        pthread_mutex_unlock(&s->lock);
        rd_release_session(s);
        return 0;
    }

    RdEncodedFrameItem* front = &s->queue[s->queue_head];
    if (front->length > (size_t)out_cap) {
        fprintf(stderr, "[rd-host-hal] dropping oversized encoded frame (%zu > %d)\n",
                front->length, out_cap);
        fflush(stderr);
        // Drop oversized frame so caller does not stall forever, and report error.
        rd_free_queue_item(front);
        s->queue_head = (s->queue_head + 1u) % RD_HOST_QUEUE_CAP;
        s->queue_count -= 1u;
        pthread_mutex_unlock(&s->lock);
        rd_release_session(s);
        return RD_HOST_ERR_BUFFER_TOO_SMALL;
    }

    RdEncodedFrameItem item = *front;
    front->bytes = NULL;
    front->length = 0;
    s->queue_head = (s->queue_head + 1u) % RD_HOST_QUEUE_CAP;
    s->queue_count -= 1u;
    pthread_mutex_unlock(&s->lock);
    rd_release_session(s);

    rd_write_u32_le(out_meta_24b + 0, item.width);
    rd_write_u32_le(out_meta_24b + 4, item.height);
    rd_write_u32_le(out_meta_24b + 8, item.flags);
    rd_write_u32_le(out_meta_24b + 12, item.codec);
    rd_write_u64_le(out_meta_24b + 16, item.capture_ts_ns);
    memcpy(out_bytes, item.bytes, item.length);
    int32_t byte_count = (int32_t)item.length;
    free(item.bytes);
    return byte_count;
}

int32_t joyeer_rd_host_request_idr(int64_t handle) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;
    pthread_mutex_lock(&s->lock);
    s->force_next_idr = true;
    CVPixelBufferRef cached = s->last_pixel_buffer;
    if (cached != NULL) CVPixelBufferRetain(cached);
    pthread_mutex_unlock(&s->lock);

    // If ScreenCaptureKit already delivered a frame, re-encode it immediately as an IDR
    // so static desktops still produce an instant keyframe when the client becomes ready.
    if (cached != NULL) {
        uint64_t now_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        rd_encode_pixel_buffer(s, cached, now_ns, true);
        CVPixelBufferRelease(cached);
    }
    rd_release_session(s);
    return RD_HOST_OK;
}

int32_t joyeer_rd_host_set_bitrate(int64_t handle, uint32_t bitrate_bps) {
    if (bitrate_bps < 500000u || bitrate_bps > 150000000u) return RD_HOST_ERR_INVALID_ARGUMENT;
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    pthread_mutex_lock(&s->lock);
    s->bitrate_bps = bitrate_bps;
    VTCompressionSessionRef enc = s->encoder;
    if (enc != NULL) CFRetain(enc);
    pthread_mutex_unlock(&s->lock);

    if (enc != NULL) {
        int32_t br = (int32_t)bitrate_bps;
        CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &br);
        VTSessionSetProperty(enc, kVTCompressionPropertyKey_AverageBitRate, num);
        CFRelease(num);
        CFRelease(enc);
    }
    rd_release_session(s);
    return RD_HOST_OK;
}

int32_t joyeer_rd_host_reconfigure_display(
    int64_t handle,
    uint32_t logical_width,
    uint32_t logical_height,
    uint32_t dpi_scale_milli) {
    if (logical_width < 320u || logical_height < 240u || logical_width > 7680u || logical_height > 4320u) {
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    bool ok = false;
    @autoreleasepool {
        pthread_mutex_lock(&s->lock);
        if (s->closing) {
            pthread_mutex_unlock(&s->lock);
            rd_release_session(s);
            return RD_HOST_ERR_INVALID_HANDLE;
        }
        s->logical_width = logical_width & ~1u;
        s->logical_height = logical_height & ~1u;
        s->dpi_scale_milli = dpi_scale_milli >= 500u ? dpi_scale_milli : 1000u;
        rd_compute_pixel_dims(s->logical_width, s->logical_height, s->dpi_scale_milli,
                              &s->pixel_width, &s->pixel_height);
        rd_setup_or_update_virtual_display_locked(s);
        VTCompressionSessionRef old_enc = s->encoder;
        s->encoder = NULL;
        SCStream* stream = s->stream != nil ? [s->stream retain] : nil;
        uint32_t px_w = s->pixel_width;
        uint32_t px_h = s->pixel_height;
        uint32_t fps = s->fps;
        uint32_t bitrate = s->bitrate_bps;
        uint32_t codec = s->codec;
        bool hide_cursor = (s->flags & RD_HOST_FLAG_HIDE_CURSOR) != 0u;
        pthread_mutex_unlock(&s->lock);

        // Invalidate the previous VideoToolbox session and build the new one outside s->lock.
        if (old_enc != NULL) {
            VTCompressionSessionCompleteFrames(old_enc, kCMTimeInvalid);
            VTCompressionSessionInvalidate(old_enc);
            CFRelease(old_enc);
        }
        VTCompressionSessionRef new_enc = rd_build_encoder(s, px_w, px_h, fps, bitrate, codec);
        if (new_enc != NULL) {
            pthread_mutex_lock(&s->lock);
            if (!s->closing) {
                s->encoder = new_enc;
                s->force_next_idr = true;
                new_enc = NULL;
                ok = true;
            }
            pthread_mutex_unlock(&s->lock);
            if (new_enc != NULL) {
                VTCompressionSessionInvalidate(new_enc);
                CFRelease(new_enc);
            }
        }

        if (stream != nil) {
            SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
            config.width = px_w;
            config.height = px_h;
            config.scalesToFit = YES;
            config.destinationRect = rd_compute_aspect_fit_rect(CGDisplayBounds(s->target_display_id), px_w, px_h);
            config.minimumFrameInterval = CMTimeMake(1, (int32_t)fps);
            config.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
            config.showsCursor = hide_cursor ? NO : YES;
            config.queueDepth = 3;
            [stream updateConfiguration:config completionHandler:^(NSError* error) { (void)error; }];
            [config release];
            [stream release];
        }
    }
    rd_release_session(s);
    return ok ? RD_HOST_OK : RD_HOST_ERR_PLATFORM;
}

static CGEventFlags rd_mac_event_flags(uint32_t mods) {
    CGEventFlags flags = 0;
    if (mods & RD_MOD_SHIFT) flags |= kCGEventFlagMaskShift;
    if (mods & RD_MOD_CTRL) flags |= kCGEventFlagMaskControl;
    if (mods & RD_MOD_ALT) flags |= kCGEventFlagMaskAlternate;
    if (mods & RD_MOD_META) flags |= kCGEventFlagMaskCommand;
    if (mods & RD_MOD_CAPS_LOCK) flags |= kCGEventFlagMaskAlphaShift;
    return flags;
}

int32_t joyeer_rd_host_inject_mouse_move(int64_t handle, int32_t x, int32_t y, bool relative) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    pthread_mutex_lock(&s->lock);
    CGRect bounds = CGDisplayBounds(s->target_display_id);
    if (relative) {
        s->cursor_x += (double)x;
        s->cursor_y += (double)y;
    } else {
        s->cursor_x = bounds.origin.x + (double)x;
        s->cursor_y = bounds.origin.y + (double)y;
    }
    if (s->cursor_x < bounds.origin.x) s->cursor_x = bounds.origin.x;
    if (s->cursor_y < bounds.origin.y) s->cursor_y = bounds.origin.y;
    if (s->cursor_x >= bounds.origin.x + bounds.size.width) s->cursor_x = bounds.origin.x + bounds.size.width - 1.0;
    if (s->cursor_y >= bounds.origin.y + bounds.size.height) s->cursor_y = bounds.origin.y + bounds.size.height - 1.0;

    CGPoint pt = CGPointMake(s->cursor_x, s->cursor_y);
    uint32_t down = s->mouse_buttons_down;
    pthread_mutex_unlock(&s->lock);
    rd_release_session(s);

    CGEventType ev_type = kCGEventMouseMoved;
    CGMouseButton btn = kCGMouseButtonLeft;
    if (down & (1u << RD_MOUSE_LEFT)) {
        ev_type = kCGEventLeftMouseDragged;
        btn = kCGMouseButtonLeft;
    } else if (down & (1u << RD_MOUSE_RIGHT)) {
        ev_type = kCGEventRightMouseDragged;
        btn = kCGMouseButtonRight;
    } else if (down & (1u << RD_MOUSE_MIDDLE)) {
        ev_type = kCGEventOtherMouseDragged;
        btn = kCGMouseButtonCenter;
    }
    CGEventRef ev = CGEventCreateMouseEvent(NULL, ev_type, pt, btn);
    if (ev == NULL) return RD_HOST_ERR_PLATFORM;
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return RD_HOST_OK;
}

int32_t joyeer_rd_host_inject_mouse_move_scaled(
    int64_t handle,
    int32_t x,
    int32_t y,
    uint32_t src_width,
    uint32_t src_height) {
    if (src_width == 0u || src_height == 0u) return RD_HOST_ERR_INVALID_ARGUMENT;
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    pthread_mutex_lock(&s->lock);
    CGRect bounds = CGDisplayBounds(s->target_display_id);
    // Invert the exact ScreenCaptureKit aspect-fit destinationRect (removes pillarbox/letterbox offset).
    CGRect dst = rd_compute_aspect_fit_rect(bounds, src_width, src_height);
    double nx = (((double)x - dst.origin.x) * bounds.size.width) / dst.size.width;
    double ny = (((double)y - dst.origin.y) * bounds.size.height) / dst.size.height;
    s->cursor_x = bounds.origin.x + nx;
    s->cursor_y = bounds.origin.y + ny;
    if (s->cursor_x < bounds.origin.x) s->cursor_x = bounds.origin.x;
    if (s->cursor_y < bounds.origin.y) s->cursor_y = bounds.origin.y;
    if (s->cursor_x >= bounds.origin.x + bounds.size.width) s->cursor_x = bounds.origin.x + bounds.size.width - 1.0;
    if (s->cursor_y >= bounds.origin.y + bounds.size.height) s->cursor_y = bounds.origin.y + bounds.size.height - 1.0;

    CGPoint pt = CGPointMake(s->cursor_x, s->cursor_y);
    uint32_t down = s->mouse_buttons_down;
    pthread_mutex_unlock(&s->lock);
    rd_release_session(s);

    CGEventType ev_type = kCGEventMouseMoved;
    CGMouseButton btn = kCGMouseButtonLeft;
    if (down & (1u << RD_MOUSE_LEFT)) {
        ev_type = kCGEventLeftMouseDragged;
        btn = kCGMouseButtonLeft;
    } else if (down & (1u << RD_MOUSE_RIGHT)) {
        ev_type = kCGEventRightMouseDragged;
        btn = kCGMouseButtonRight;
    } else if (down & (1u << RD_MOUSE_MIDDLE)) {
        ev_type = kCGEventOtherMouseDragged;
        btn = kCGMouseButtonCenter;
    }
    CGEventRef ev = CGEventCreateMouseEvent(NULL, ev_type, pt, btn);
    if (ev == NULL) return RD_HOST_ERR_PLATFORM;
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return RD_HOST_OK;
}

int32_t joyeer_rd_host_inject_mouse_button(int64_t handle, uint32_t button, bool pressed) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    pthread_mutex_lock(&s->lock);
    if (button < 8u) {
        if (pressed) s->mouse_buttons_down |= (1u << button);
        else s->mouse_buttons_down &= ~(1u << button);
    }
    CGPoint pt = CGPointMake(s->cursor_x, s->cursor_y);
    pthread_mutex_unlock(&s->lock);
    rd_release_session(s);

    CGEventType ev_type = pressed ? kCGEventLeftMouseDown : kCGEventLeftMouseUp;
    CGMouseButton cg_btn = kCGMouseButtonLeft;
    if (button == RD_MOUSE_RIGHT) {
        ev_type = pressed ? kCGEventRightMouseDown : kCGEventRightMouseUp;
        cg_btn = kCGMouseButtonRight;
    } else if (button == RD_MOUSE_MIDDLE) {
        ev_type = pressed ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
        cg_btn = kCGMouseButtonCenter;
    } else if (button == RD_MOUSE_BACK || button == RD_MOUSE_FORWARD) {
        ev_type = pressed ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
        cg_btn = (CGMouseButton)button;
    }

    CGEventRef ev = CGEventCreateMouseEvent(NULL, ev_type, pt, cg_btn);
    if (ev == NULL) return RD_HOST_ERR_PLATFORM;
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return RD_HOST_OK;
}

int32_t joyeer_rd_host_inject_mouse_wheel(int64_t handle, int32_t delta_x, int32_t delta_y) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;
    rd_release_session(s);

    CGEventRef ev = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitPixel, 2, delta_y, delta_x);
    if (ev == NULL) return RD_HOST_ERR_PLATFORM;
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return RD_HOST_OK;
}

int32_t joyeer_rd_host_inject_key_event(
    int64_t handle,
    uint32_t mac_keycode,
    uint32_t modifiers,
    bool pressed) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;
    rd_release_session(s);

    CGEventRef ev = CGEventCreateKeyboardEvent(NULL, (CGKeyCode)mac_keycode, pressed ? true : false);
    if (ev == NULL) return RD_HOST_ERR_PLATFORM;
    CGEventSetFlags(ev, rd_mac_event_flags(modifiers));
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return RD_HOST_OK;
}

int32_t joyeer_rd_host_inject_unicode_char(
    int64_t handle,
    uint16_t utf16_unit,
    bool pressed) {
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;
    rd_release_session(s);

    CGEventRef ev = CGEventCreateKeyboardEvent(NULL, 0, pressed ? true : false);
    if (ev == NULL) return RD_HOST_ERR_PLATFORM;
    UniChar ch = (UniChar)utf16_unit;
    CGEventKeyboardSetUnicodeString(ev, 1, &ch);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return RD_HOST_OK;
}

typedef int32_t (*RdCgsCursorSeedFn)(void);

int32_t joyeer_rd_host_poll_cursor_shape(
    int64_t handle,
    uint32_t last_seed,
    uint8_t* out_header_16b,
    uint8_t* out_rgba,
    int32_t out_rgba_cap) {
    if (out_header_16b == NULL || out_rgba == NULL || out_rgba_cap < 4) {
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;
    pthread_mutex_lock(&s->lock);
    CGDirectDisplayID disp_id = s->target_display_id;
    uint32_t px_w = s->pixel_width;
    uint32_t px_h = s->pixel_height;
    pthread_mutex_unlock(&s->lock);
    rd_release_session(s);

    static RdCgsCursorSeedFn cgs_seed_fn = NULL;
    static bool seed_resolved = false;
    if (!seed_resolved) {
        cgs_seed_fn = (RdCgsCursorSeedFn)dlsym(RTLD_DEFAULT, "CGSCurrentCursorSeed");
        seed_resolved = true;
    }

    uint32_t seed = cgs_seed_fn != NULL ? (uint32_t)cgs_seed_fn() : 1u;
    if (seed == last_seed) return 0;

    @autoreleasepool {
        NSCursor* cursor = [NSCursor currentSystemCursor];
        if (cursor == nil) cursor = [NSCursor arrowCursor];
        if (cursor == nil) return 0;

        NSImage* img = [cursor image];
        if (img == nil) return 0;
        NSSize sz = [img size];
        if (sz.width <= 0.0 || sz.height <= 0.0) return 0;

        // Match cursor pixel scale to the exact rendered video point-to-pixel scale
        // so the Windows hardware cursor matches macOS UI size proportionally on HiDPI displays.
        CGRect bounds = CGDisplayBounds(disp_id);
        CGRect dst = rd_compute_aspect_fit_rect(bounds, px_w, px_h);
        double cur_scale = (bounds.size.height > 0.0 && dst.size.height > 0.0)
            ? (dst.size.height / bounds.size.height)
            : 1.0;
        if (cur_scale < 0.5) cur_scale = 0.5;
        if (cur_scale > 3.0) cur_scale = 3.0;
        if (sz.width * cur_scale > (double)RD_HOST_MAX_CURSOR_DIM) {
            cur_scale = (double)RD_HOST_MAX_CURSOR_DIM / sz.width;
        }
        if (sz.height * cur_scale > (double)RD_HOST_MAX_CURSOR_DIM) {
            cur_scale = (double)RD_HOST_MAX_CURSOR_DIM / sz.height;
        }

        uint32_t w = (uint32_t)lround(sz.width * cur_scale);
        uint32_t h = (uint32_t)lround(sz.height * cur_scale);
        if (w < 1u) w = 1u;
        if (h < 1u) h = 1u;
        if (w > RD_HOST_MAX_CURSOR_DIM) w = RD_HOST_MAX_CURSOR_DIM;
        if (h > RD_HOST_MAX_CURSOR_DIM) h = RD_HOST_MAX_CURSOR_DIM;

        size_t rgba_bytes = (size_t)w * (size_t)h * 4u;
        if (rgba_bytes > (size_t)out_rgba_cap) return RD_HOST_ERR_BUFFER_TOO_SMALL;

        memset(out_rgba, 0, rgba_bytes);
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGContextRef ctx = CGBitmapContextCreate(
            out_rgba,
            w,
            h,
            8,
            (size_t)w * 4u,
            cs,
            kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(cs);
        if (ctx == NULL) return RD_HOST_ERR_PLATFORM;

        CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
        NSRect rect = NSMakeRect(0, 0, (CGFloat)w, (CGFloat)h);
        CGImageRef cg_img = [img CGImageForProposedRect:&rect context:nil hints:nil];
        if (cg_img != NULL) {
            CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), cg_img);
        }
        CGContextRelease(ctx);

        // Un-premultiply RGBA for crisp Windows 32bpp cursor alpha compositing.
        size_t pixel_count = (size_t)w * (size_t)h;
        for (size_t i = 0; i < pixel_count; ++i) {
            uint8_t a = out_rgba[i * 4u + 3u];
            if (a > 0u && a < 255u) {
                uint32_t r = ((uint32_t)out_rgba[i * 4u + 0u] * 255u) / a;
                uint32_t g = ((uint32_t)out_rgba[i * 4u + 1u] * 255u) / a;
                uint32_t b = ((uint32_t)out_rgba[i * 4u + 2u] * 255u) / a;
                out_rgba[i * 4u + 0u] = (uint8_t)(r > 255u ? 255u : r);
                out_rgba[i * 4u + 1u] = (uint8_t)(g > 255u ? 255u : g);
                out_rgba[i * 4u + 2u] = (uint8_t)(b > 255u ? 255u : b);
            }
        }

        NSPoint hot = [cursor hotSpot];
        long hx_l = lround(hot.x * cur_scale);
        long hy_l = lround(hot.y * cur_scale);
        uint16_t hx = hx_l > 0 ? (uint16_t)hx_l : 0u;
        uint16_t hy = hy_l > 0 ? (uint16_t)hy_l : 0u;
        if (hx >= w) hx = (uint16_t)(w - 1u);
        if (hy >= h) hy = (uint16_t)(h - 1u);

        rd_write_u32_le(out_header_16b + 0, seed);
        rd_write_u16_le(out_header_16b + 4, (uint16_t)w);
        rd_write_u16_le(out_header_16b + 6, (uint16_t)h);
        rd_write_u16_le(out_header_16b + 8, hx);
        rd_write_u16_le(out_header_16b + 10, hy);
        rd_write_u32_le(out_header_16b + 12, RD_HOST_CURSOR_FLAG_VISIBLE);
        return (int32_t)rgba_bytes;
    }
}

int32_t joyeer_rd_host_poll_clipboard_utf8(
    int64_t handle,
    int64_t last_change_count,
    uint8_t* out_change_count_8b,
    uint8_t* out_utf8,
    int32_t out_cap) {
    if (out_change_count_8b == NULL || out_utf8 == NULL || out_cap <= 0) {
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;
    rd_release_session(s);

    @autoreleasepool {
        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        if (pb == nil) return RD_HOST_CLIPBOARD_UNCHANGED;
        int64_t count = (int64_t)[pb changeCount];
        rd_write_u64_le(out_change_count_8b, (uint64_t)count);
        if (count == last_change_count) return RD_HOST_CLIPBOARD_UNCHANGED;

        NSString* str = [pb stringForType:NSPasteboardTypeString];
        if (str == nil) return RD_HOST_CLIPBOARD_UNCHANGED;
        const char* utf8 = [str UTF8String];
        if (utf8 == NULL) return 0;
        size_t len = strlen(utf8);
        if (len > (size_t)out_cap) len = (size_t)out_cap;
        if (len > 0) memcpy(out_utf8, utf8, len);
        return (int32_t)len;
    }
}

int32_t joyeer_rd_host_set_clipboard_utf8(
    int64_t handle,
    const uint8_t* utf8,
    int64_t utf8_len) {
    if (utf8_len < 0 || (utf8_len > 0 && utf8 == NULL)) {
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }
    RdHostSession* s = rd_acquire_session(handle);
    if (s == NULL) return RD_HOST_ERR_INVALID_HANDLE;
    rd_release_session(s);

    @autoreleasepool {
        NSString* str = [[NSString alloc] initWithBytes:utf8
                                                 length:(NSUInteger)utf8_len
                                               encoding:NSUTF8StringEncoding];
        if (str == nil) return RD_HOST_ERR_INVALID_ARGUMENT;
        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        if (pb == nil) {
            [str release];
            return RD_HOST_ERR_PLATFORM;
        }
        [pb clearContents];
        BOOL ok = [pb setString:str forType:NSPasteboardTypeString];
        [str release];
        return ok ? RD_HOST_OK : RD_HOST_ERR_PLATFORM;
    }
}

#endif // defined(__APPLE__) && !TARGET_OS_IPHONE
