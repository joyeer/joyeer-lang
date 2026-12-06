#if defined(__APPLE__) && !TARGET_OS_IPHONE

@import Foundation;
@import CoreMedia;
@import CoreVideo;
@import VideoToolbox;

#include "rd_host_native.h"

#include <os/lock.h>
#include <stdlib.h>
#include <string.h>

#define RD_DEC_MAX_SESSIONS 16u

static inline void rd_dec_write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void rd_dec_write_u32_be(uint8_t* dst, uint32_t v) {
    dst[0] = (uint8_t)((v >> 24) & 0xFFu);
    dst[1] = (uint8_t)((v >> 16) & 0xFFu);
    dst[2] = (uint8_t)((v >> 8) & 0xFFu);
    dst[3] = (uint8_t)(v & 0xFFu);
}

typedef struct RdDecoderSession {
    uint32_t codec;
    CMVideoFormatDescriptionRef fmt_desc;
    VTDecompressionSessionRef session;

    uint8_t* vps;
    size_t vps_len;
    uint8_t* sps;
    size_t sps_len;
    uint8_t* pps;
    size_t pps_len;

    bool got_frame;
    uint32_t last_width;
    uint32_t last_height;
    uint32_t last_center_luma;
    uint32_t last_checksum;
} RdDecoderSession;

typedef struct RdDecoderSlot {
    uint32_t generation;
    bool occupied;
    RdDecoderSession* dec;
} RdDecoderSlot;

static os_unfair_lock g_dec_lock = OS_UNFAIR_LOCK_INIT;
static RdDecoderSlot g_dec_slots[RD_DEC_MAX_SESSIONS];

static int64_t rd_dec_encode_handle(uint32_t slot, uint32_t gen) {
    return ((int64_t)gen << 16) | (int64_t)(slot + 1u);
}

static bool rd_dec_decode_handle(int64_t handle, uint32_t* out_slot, uint32_t* out_gen) {
    if (handle <= 0) return false;
    uint32_t slot_plus_one = (uint32_t)(handle & 0xFFFF);
    uint32_t gen = (uint32_t)(((uint64_t)handle >> 16) & 0xFFFFFFFFu);
    if (slot_plus_one == 0 || slot_plus_one > RD_DEC_MAX_SESSIONS || gen == 0) return false;
    *out_slot = slot_plus_one - 1u;
    *out_gen = gen;
    return true;
}

static RdDecoderSession* rd_dec_lookup(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!rd_dec_decode_handle(handle, &slot, &gen)) return NULL;
    os_unfair_lock_lock(&g_dec_lock);
    RdDecoderSession* d = NULL;
    if (g_dec_slots[slot].occupied && g_dec_slots[slot].generation == gen) {
        d = g_dec_slots[slot].dec;
    }
    os_unfair_lock_unlock(&g_dec_lock);
    return d;
}

static void rd_dec_output_cb(
    void* decompression_output_ref_con,
    void* source_frame_ref_con,
    OSStatus status,
    VTDecodeInfoFlags info_flags,
    CVImageBufferRef image_buffer,
    CMTime pts,
    CMTime duration) {
    (void)source_frame_ref_con;
    (void)info_flags;
    (void)pts;
    (void)duration;
    RdDecoderSession* d = (RdDecoderSession*)decompression_output_ref_con;
    if (d == NULL || status != noErr || image_buffer == NULL) return;

    CVPixelBufferLockBaseAddress(image_buffer, kCVPixelBufferLock_ReadOnly);
    uint32_t w = (uint32_t)CVPixelBufferGetWidth(image_buffer);
    uint32_t h = (uint32_t)CVPixelBufferGetHeight(image_buffer);
    const uint8_t* y_plane = (const uint8_t*)CVPixelBufferGetBaseAddressOfPlane(image_buffer, 0);
    size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(image_buffer, 0);

    uint64_t sum = 0;
    uint32_t samples = 0;
    uint32_t hash = 2166136261u;
    if (y_plane != NULL && w >= 4u && h >= 4u) {
        uint32_t y0 = h / 4u;
        uint32_t y1 = (h * 3u) / 4u;
        uint32_t x0 = w / 4u;
        uint32_t x1 = (w * 3u) / 4u;
        for (uint32_t y = y0; y < y1; y += 8u) {
            const uint8_t* row = y_plane + (size_t)y * y_stride;
            for (uint32_t x = x0; x < x1; x += 8u) {
                uint8_t p = row[x];
                sum += p;
                samples += 1u;
                hash ^= p;
                hash *= 16777619u;
            }
        }
    }
    CVPixelBufferUnlockBaseAddress(image_buffer, kCVPixelBufferLock_ReadOnly);

    d->got_frame = true;
    d->last_width = w;
    d->last_height = h;
    d->last_center_luma = samples > 0 ? (uint32_t)(sum / samples) : 0u;
    d->last_checksum = hash;
}

static bool rd_dec_rebuild_session(RdDecoderSession* d) {
    if (d->session != NULL) {
        VTDecompressionSessionInvalidate(d->session);
        CFRelease(d->session);
        d->session = NULL;
    }
    if (d->fmt_desc != NULL) {
        CFRelease(d->fmt_desc);
        d->fmt_desc = NULL;
    }

    OSStatus fmt_status = -1;
    if (d->codec == RD_CODEC_HEVC) {
        if (d->vps == NULL || d->sps == NULL || d->pps == NULL) return false;
        const uint8_t* ptrs[3] = {d->vps, d->sps, d->pps};
        size_t sizes[3] = {d->vps_len, d->sps_len, d->pps_len};
        fmt_status = CMVideoFormatDescriptionCreateFromHEVCParameterSets(
            kCFAllocatorDefault, 3, ptrs, sizes, 4, NULL, &d->fmt_desc);
    } else {
        if (d->sps == NULL || d->pps == NULL) return false;
        const uint8_t* ptrs[2] = {d->sps, d->pps};
        size_t sizes[2] = {d->sps_len, d->pps_len};
        fmt_status = CMVideoFormatDescriptionCreateFromH264ParameterSets(
            kCFAllocatorDefault, 2, ptrs, sizes, 4, &d->fmt_desc);
    }
    if (fmt_status != noErr || d->fmt_desc == NULL) return false;

    CFMutableDictionaryRef dst_attrs = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    int32_t pix_fmt = (int32_t)kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFNumberRef pix_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pix_fmt);
    CFDictionarySetValue(dst_attrs, kCVPixelBufferPixelFormatTypeKey, pix_num);
    CFRelease(pix_num);

    VTDecompressionOutputCallbackRecord cb;
    cb.decompressionOutputCallback = rd_dec_output_cb;
    cb.decompressionOutputRefCon = d;

    OSStatus status = VTDecompressionSessionCreate(
        kCFAllocatorDefault,
        d->fmt_desc,
        NULL,
        dst_attrs,
        &cb,
        &d->session);
    CFRelease(dst_attrs);
    return status == noErr && d->session != NULL;
}

static size_t rd_find_start_code(const uint8_t* data, size_t len, size_t from, size_t* out_sc_len) {
    for (size_t i = from; i + 3u <= len; ++i) {
        if (data[i] == 0x00 && data[i + 1] == 0x00) {
            if (i + 3u < len && data[i + 2] == 0x00 && data[i + 3] == 0x01) {
                *out_sc_len = 4u;
                return i;
            }
            if (data[i + 2] == 0x01) {
                *out_sc_len = 3u;
                return i;
            }
        }
    }
    *out_sc_len = 0u;
    return len;
}

static void rd_replace_buf(uint8_t** dst, size_t* dst_len, const uint8_t* src, size_t len) {
    free(*dst);
    *dst = (uint8_t*)malloc(len);
    if (*dst != NULL) {
        memcpy(*dst, src, len);
        *dst_len = len;
    } else {
        *dst_len = 0;
    }
}

int64_t joyeer_rd_decoder_create(uint32_t codec) {
    if (codec != RD_CODEC_H264 && codec != RD_CODEC_HEVC) return RD_HOST_ERR_INVALID_ARGUMENT;
    RdDecoderSession* d = (RdDecoderSession*)calloc(1, sizeof(RdDecoderSession));
    if (d == NULL) return RD_HOST_ERR_PLATFORM;
    d->codec = codec;

    os_unfair_lock_lock(&g_dec_lock);
    int64_t handle = RD_HOST_ERR_PLATFORM;
    for (uint32_t i = 0; i < RD_DEC_MAX_SESSIONS; ++i) {
        if (!g_dec_slots[i].occupied) {
            g_dec_slots[i].generation += 1u;
            if (g_dec_slots[i].generation == 0u) g_dec_slots[i].generation = 1u;
            g_dec_slots[i].occupied = true;
            g_dec_slots[i].dec = d;
            handle = rd_dec_encode_handle(i, g_dec_slots[i].generation);
            break;
        }
    }
    os_unfair_lock_unlock(&g_dec_lock);
    if (handle <= 0) free(d);
    return handle;
}

void joyeer_rd_decoder_destroy(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!rd_dec_decode_handle(handle, &slot, &gen)) return;

    os_unfair_lock_lock(&g_dec_lock);
    RdDecoderSession* d = NULL;
    if (g_dec_slots[slot].occupied && g_dec_slots[slot].generation == gen) {
        d = g_dec_slots[slot].dec;
        g_dec_slots[slot].occupied = false;
        g_dec_slots[slot].dec = NULL;
    }
    os_unfair_lock_unlock(&g_dec_lock);
    if (d == NULL) return;

    if (d->session != NULL) {
        VTDecompressionSessionWaitForAsynchronousFrames(d->session);
        VTDecompressionSessionInvalidate(d->session);
        CFRelease(d->session);
    }
    if (d->fmt_desc != NULL) CFRelease(d->fmt_desc);
    free(d->vps);
    free(d->sps);
    free(d->pps);
    free(d);
}

int32_t joyeer_rd_decoder_decode_annexb(
    int64_t handle,
    const uint8_t* annexb_bytes,
    int64_t annexb_len,
    uint8_t* out_info_16b) {
    if (annexb_bytes == NULL || annexb_len <= 4 || out_info_16b == NULL) {
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }
    RdDecoderSession* d = rd_dec_lookup(handle);
    if (d == NULL) return RD_HOST_ERR_INVALID_HANDLE;

    size_t len = (size_t)annexb_len;
    size_t avcc_cap = len + (len / 3u) + 64u;
    uint8_t* avcc_buf = (uint8_t*)malloc(avcc_cap);
    if (avcc_buf == NULL) return RD_HOST_ERR_PLATFORM;
    size_t avcc_len = 0;
    bool params_changed = false;

    size_t sc_len = 0;
    size_t pos = rd_find_start_code(annexb_bytes, len, 0, &sc_len);
    while (pos < len) {
        size_t nal_start = pos + sc_len;
        size_t next_sc_len = 0;
        size_t next_pos = rd_find_start_code(annexb_bytes, len, nal_start, &next_sc_len);
        size_t nal_len = next_pos - nal_start;
        if (nal_len > 0) {
            const uint8_t* nal = annexb_bytes + nal_start;
            bool is_param = false;
            if (d->codec == RD_CODEC_HEVC) {
                uint8_t nal_type = (nal[0] >> 1) & 0x3Fu;
                if (nal_type == 32u) {
                    if (d->vps == NULL || d->vps_len != nal_len || memcmp(d->vps, nal, nal_len) != 0) {
                        rd_replace_buf(&d->vps, &d->vps_len, nal, nal_len);
                        params_changed = true;
                    }
                    is_param = true;
                } else if (nal_type == 33u) {
                    if (d->sps == NULL || d->sps_len != nal_len || memcmp(d->sps, nal, nal_len) != 0) {
                        rd_replace_buf(&d->sps, &d->sps_len, nal, nal_len);
                        params_changed = true;
                    }
                    is_param = true;
                } else if (nal_type == 34u) {
                    if (d->pps == NULL || d->pps_len != nal_len || memcmp(d->pps, nal, nal_len) != 0) {
                        rd_replace_buf(&d->pps, &d->pps_len, nal, nal_len);
                        params_changed = true;
                    }
                    is_param = true;
                }
            } else {
                uint8_t nal_type = nal[0] & 0x1Fu;
                if (nal_type == 7u) {
                    if (d->sps == NULL || d->sps_len != nal_len || memcmp(d->sps, nal, nal_len) != 0) {
                        rd_replace_buf(&d->sps, &d->sps_len, nal, nal_len);
                        params_changed = true;
                    }
                    is_param = true;
                } else if (nal_type == 8u) {
                    if (d->pps == NULL || d->pps_len != nal_len || memcmp(d->pps, nal, nal_len) != 0) {
                        rd_replace_buf(&d->pps, &d->pps_len, nal, nal_len);
                        params_changed = true;
                    }
                    is_param = true;
                }
            }
            if (!is_param) {
                if (avcc_len + 4u + nal_len > avcc_cap) {
                    size_t new_cap = avcc_cap * 2u;
                    while (new_cap < avcc_len + 4u + nal_len) new_cap *= 2u;
                    uint8_t* grown = (uint8_t*)realloc(avcc_buf, new_cap);
                    if (grown == NULL) {
                        free(avcc_buf);
                        return RD_HOST_ERR_PLATFORM;
                    }
                    avcc_buf = grown;
                    avcc_cap = new_cap;
                }
                rd_dec_write_u32_be(avcc_buf + avcc_len, (uint32_t)nal_len);
                avcc_len += 4u;
                memcpy(avcc_buf + avcc_len, nal, nal_len);
                avcc_len += nal_len;
            }
        }
        pos = next_pos;
        sc_len = next_sc_len;
    }

    if ((params_changed || d->session == NULL) && !rd_dec_rebuild_session(d)) {
        free(avcc_buf);
        return RD_HOST_ERR_PLATFORM;
    }
    if (avcc_len == 0u) {
        free(avcc_buf);
        return RD_HOST_ERR_INVALID_ARGUMENT;
    }

    CMBlockBufferRef block = NULL;
    OSStatus status = CMBlockBufferCreateWithMemoryBlock(
        kCFAllocatorDefault,
        avcc_buf,
        avcc_len,
        kCFAllocatorNull,
        NULL,
        0,
        avcc_len,
        0,
        &block);
    if (status != noErr || block == NULL) {
        free(avcc_buf);
        return RD_HOST_ERR_PLATFORM;
    }

    CMSampleBufferRef sample = NULL;
    const size_t sample_sizes[1] = {avcc_len};
    status = CMSampleBufferCreateReady(
        kCFAllocatorDefault,
        block,
        d->fmt_desc,
        1,
        0,
        NULL,
        1,
        sample_sizes,
        &sample);
    CFRelease(block);
    if (status != noErr || sample == NULL) {
        free(avcc_buf);
        return RD_HOST_ERR_PLATFORM;
    }

    d->got_frame = false;
    VTDecodeInfoFlags flags_out = 0;
    status = VTDecompressionSessionDecodeFrame(d->session, sample, 0, NULL, &flags_out);
    if (status == noErr) {
        VTDecompressionSessionWaitForAsynchronousFrames(d->session);
    }
    CFRelease(sample);
    free(avcc_buf);

    if (status != noErr || !d->got_frame) {
        return RD_HOST_ERR_PLATFORM;
    }

    rd_dec_write_u32_le(out_info_16b + 0, d->last_width);
    rd_dec_write_u32_le(out_info_16b + 4, d->last_height);
    rd_dec_write_u32_le(out_info_16b + 8, d->last_center_luma);
    rd_dec_write_u32_le(out_info_16b + 12, d->last_checksum);
    return RD_HOST_OK;
}

#endif // defined(__APPLE__) && !TARGET_OS_IPHONE
