#ifdef __APPLE__

@import CoreFoundation;
@import CoreGraphics;
@import CoreText;

#include "ui_native.h"

#include <math.h>
#include <os/lock.h>
#include <stdlib.h>
#include <string.h>

#define JOYEER_UI_MAX_TEXT_ENGINES 32u

static void ct_write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void ct_write_i32_le(uint8_t* dst, int32_t v) {
    ct_write_u32_le(dst, (uint32_t)v);
}

static void ct_write_f32_le(uint8_t* dst, float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    ct_write_u32_le(dst, bits);
}

static CGFloat map_css_weight_to_ct(uint32_t weight) {
    // CoreText kCTFontWeightTrait spans roughly [-0.8 (UltraLight) .. +0.62 (Black)], 0.0 = Regular.
    if (weight <= 150u) return -0.80;
    if (weight <= 250u) return -0.60;
    if (weight <= 350u) return -0.40;
    if (weight <= 450u) return 0.00;
    if (weight <= 550u) return 0.23;
    if (weight <= 650u) return 0.30;
    if (weight <= 750u) return 0.40;
    if (weight <= 850u) return 0.56;
    return 0.62;
}

static bool ct_decode_utf8_to_utf16(
    const uint8_t* bytes,
    int64_t len,
    UniChar** out_u16,
    uint32_t** out_u8_offsets,
    size_t* out_count) {
    *out_u16 = NULL;
    *out_u8_offsets = NULL;
    *out_count = 0;
    if (len == 0) return true;
    if (!bytes || len < 0) return false;

    size_t cap = (size_t)len + 4u;
    UniChar* u16 = (UniChar*)malloc(cap * sizeof(UniChar));
    uint32_t* offs = (uint32_t*)malloc(cap * sizeof(uint32_t));
    if (!u16 || !offs) {
        free(u16);
        free(offs);
        return false;
    }

    size_t count = 0;
    int64_t i = 0;
    while (i < len) {
        uint32_t start = (uint32_t)i;
        uint8_t b0 = bytes[i];
        uint32_t cp = 0xFFFDu;
        if (b0 < 0x80u) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < len && (bytes[i + 1] & 0xC0u) == 0x80u) {
            cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(bytes[i + 1] & 0x3Fu);
            if (cp < 0x80u) cp = 0xFFFDu;
            i += 2;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < len &&
                   (bytes[i + 1] & 0xC0u) == 0x80u && (bytes[i + 2] & 0xC0u) == 0x80u) {
            cp = ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)(bytes[i + 1] & 0x3Fu) << 6) |
                 (uint32_t)(bytes[i + 2] & 0x3Fu);
            if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
            i += 3;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < len &&
                   (bytes[i + 1] & 0xC0u) == 0x80u && (bytes[i + 2] & 0xC0u) == 0x80u &&
                   (bytes[i + 3] & 0xC0u) == 0x80u) {
            cp = ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)(bytes[i + 1] & 0x3Fu) << 12) |
                 ((uint32_t)(bytes[i + 2] & 0x3Fu) << 6) | (uint32_t)(bytes[i + 3] & 0x3Fu);
            if (cp < 0x10000u || cp > 0x10FFFFu) cp = 0xFFFDu;
            i += 4;
        } else {
            i += 1;
        }

        if (count + 2u >= cap) {
            cap *= 2u;
            UniChar* nu = (UniChar*)realloc(u16, cap * sizeof(UniChar));
            uint32_t* no = (uint32_t*)realloc(offs, cap * sizeof(uint32_t));
            if (!nu || !no) {
                free(nu ? nu : u16);
                free(no ? no : offs);
                return false;
            }
            u16 = nu;
            offs = no;
        }

        if (cp <= 0xFFFFu) {
            u16[count] = (UniChar)cp;
            offs[count] = start;
            count += 1u;
        } else {
            uint32_t adj = cp - 0x10000u;
            u16[count] = (UniChar)(0xD800u + (adj >> 10));
            offs[count] = start;
            count += 1u;
            u16[count] = (UniChar)(0xDC00u + (adj & 0x3FFu));
            offs[count] = start;
            count += 1u;
        }
    }

    *out_u16 = u16;
    *out_u8_offsets = offs;
    *out_count = count;
    return true;
}

typedef struct CtFaceEntry {
    CTFontRef font;        /* retained at canonical 16pt */
    CFStringRef ps_name;   /* retained PostScript name for dedup */
} CtFaceEntry;

typedef struct CtResolvedFont {
    uint32_t primary_face_id;
    uint32_t weight;
    uint32_t style;
    CTFontRef base_font;   /* retained at canonical 16pt */
} CtResolvedFont;

typedef struct JoyeerCtEngine {
    CtFaceEntry* faces;
    size_t face_count;
    size_t face_cap;

    CtResolvedFont* fonts;
    size_t font_count;
    size_t font_cap;
} JoyeerCtEngine;

typedef struct CtEngineSlot {
    uint32_t generation;
    bool occupied;
    JoyeerCtEngine* engine;
} CtEngineSlot;

static os_unfair_lock g_ct_lock = OS_UNFAIR_LOCK_INIT;
static CtEngineSlot g_ct_slots[JOYEER_UI_MAX_TEXT_ENGINES];

static int64_t ct_encode_handle(uint32_t slot, uint32_t generation) {
    return ((int64_t)generation << 16) | (int64_t)(slot + 1u);
}

static bool ct_decode_handle(int64_t handle, uint32_t* out_slot, uint32_t* out_gen) {
    if (handle <= 0) return false;
    uint32_t slot_plus_one = (uint32_t)(handle & 0xFFFF);
    uint32_t gen = (uint32_t)(((uint64_t)handle >> 16) & 0xFFFFFFFFu);
    if (slot_plus_one == 0 || slot_plus_one > JOYEER_UI_MAX_TEXT_ENGINES || gen == 0) return false;
    *out_slot = slot_plus_one - 1u;
    *out_gen = gen;
    return true;
}

static JoyeerCtEngine* ct_lookup_locked(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!ct_decode_handle(handle, &slot, &gen)) return NULL;
    if (!g_ct_slots[slot].occupied || g_ct_slots[slot].generation != gen) return NULL;
    return g_ct_slots[slot].engine;
}

static void ct_destroy_engine(JoyeerCtEngine* eng) {
    if (!eng) return;
    for (size_t i = 0; i < eng->face_count; ++i) {
        if (eng->faces[i].font) CFRelease(eng->faces[i].font);
        if (eng->faces[i].ps_name) CFRelease(eng->faces[i].ps_name);
    }
    for (size_t i = 0; i < eng->font_count; ++i) {
        if (eng->fonts[i].base_font) CFRelease(eng->fonts[i].base_font);
    }
    free(eng->faces);
    free(eng->fonts);
    free(eng);
}

static uint32_t ct_register_face(JoyeerCtEngine* eng, CTFontRef font) {
    if (!eng || !font) return 0;
    CFStringRef ps = CTFontCopyPostScriptName(font);
    if (!ps) return 0;
    for (size_t i = 0; i < eng->face_count; ++i) {
        if (CFEqual(eng->faces[i].ps_name, ps)) {
            CFRelease(ps);
            return (uint32_t)(i + 1u);
        }
    }
    if (eng->face_count == eng->face_cap) {
        size_t next_cap = eng->face_cap > 0 ? eng->face_cap * 2u : 16u;
        CtFaceEntry* grown = (CtFaceEntry*)realloc(eng->faces, next_cap * sizeof(CtFaceEntry));
        if (!grown) {
            CFRelease(ps);
            return 0;
        }
        eng->faces = grown;
        eng->face_cap = next_cap;
    }
    CTFontRef canonical = CTFontCreateCopyWithAttributes(font, 16.0, NULL, NULL);
    if (!canonical) {
        canonical = (CTFontRef)CFRetain(font);
    }
    eng->faces[eng->face_count].font = canonical;
    eng->faces[eng->face_count].ps_name = ps;
    eng->face_count += 1u;
    return (uint32_t)eng->face_count;
}

static CTFontRef ct_lookup_face(JoyeerCtEngine* eng, uint32_t face_id) {
    if (!eng || face_id == 0 || (size_t)face_id > eng->face_count) return NULL;
    return eng->faces[face_id - 1u].font;
}

static CTFontRef ct_create_styled_font(const uint8_t* family_utf8, int64_t family_len,
                                       uint32_t weight, uint32_t style) {
    CTFontRef base = NULL;
    if (family_utf8 && family_len > 0) {
        CFStringRef fam = CFStringCreateWithBytes(
            kCFAllocatorDefault, family_utf8, (CFIndex)family_len, kCFStringEncodingUTF8, false);
        if (fam) {
            // Check whether the requested family actually exists; otherwise fall back to system UI font.
            CFDictionaryRef attrs = CFDictionaryCreate(
                kCFAllocatorDefault,
                (const void**)&kCTFontFamilyNameAttribute,
                (const void**)&fam,
                1,
                &kCFTypeDictionaryKeyCallBacks,
                &kCFTypeDictionaryValueCallBacks);
            if (attrs) {
                CTFontDescriptorRef desc = CTFontDescriptorCreateWithAttributes(attrs);
                if (desc) {
                    CFArrayRef matches = CTFontDescriptorCreateMatchingFontDescriptors(desc, NULL);
                    if (matches && CFArrayGetCount(matches) > 0) {
                        base = CTFontCreateWithFontDescriptor(desc, 16.0, NULL);
                    }
                    if (matches) CFRelease(matches);
                    CFRelease(desc);
                }
                CFRelease(attrs);
            }
            CFRelease(fam);
        }
    }
    if (!base) {
        base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 16.0, NULL);
    }
    if (!base) {
        base = CTFontCreateWithName(CFSTR("Helvetica"), 16.0, NULL);
    }
    if (!base) return NULL;

    // Apply requested weight & italic traits where available.
    CGFloat ct_weight = map_css_weight_to_ct(weight);
    CFNumberRef weight_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberCGFloatType, &ct_weight);
    CTFontSymbolicTraits sym = 0;
    if (weight >= 600u) sym |= kCTFontTraitBold;
    if (style == JOYEER_UI_FONT_STYLE_ITALIC) sym |= kCTFontTraitItalic;
    CFNumberRef sym_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &sym);

    if (weight_num && sym_num) {
        const void* trait_keys[2] = { kCTFontWeightTrait, kCTFontSymbolicTrait };
        const void* trait_vals[2] = { weight_num, sym_num };
        CFDictionaryRef traits = CFDictionaryCreate(
            kCFAllocatorDefault, trait_keys, trait_vals, 2,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        if (traits) {
            const void* attr_keys[1] = { kCTFontTraitsAttribute };
            const void* attr_vals[1] = { traits };
            CFDictionaryRef attrs = CFDictionaryCreate(
                kCFAllocatorDefault, attr_keys, attr_vals, 1,
                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            if (attrs) {
                CTFontDescriptorRef base_desc = CTFontCopyFontDescriptor(base);
                if (base_desc) {
                    CTFontDescriptorRef styled_desc = CTFontDescriptorCreateCopyWithAttributes(base_desc, attrs);
                    if (styled_desc) {
                        CTFontRef styled = CTFontCreateCopyWithAttributes(base, 16.0, NULL, styled_desc);
                        if (styled) {
                            CFRelease(base);
                            base = styled;
                        }
                        CFRelease(styled_desc);
                    }
                    CFRelease(base_desc);
                }
                CFRelease(attrs);
            }
            CFRelease(traits);
        }
    }
    if (weight_num) CFRelease(weight_num);
    if (sym_num) CFRelease(sym_num);

    // Ensure bold/italic symbolic traits take effect even on system UI font descriptors.
    if (sym != 0) {
        CTFontRef with_traits = CTFontCreateCopyWithSymbolicTraits(base, 16.0, NULL, sym, sym);
        if (with_traits) {
            CFRelease(base);
            base = with_traits;
        }
    }
    return base;
}

typedef struct CtShapedGlyph {
    uint32_t font_face_id;
    uint32_t glyph_id;
    float x;
    float y;
    float advance;
    uint32_t utf8_offset;
} CtShapedGlyph;

int64_t joyeer_ui_text_create(void) {
    JoyeerCtEngine* eng = (JoyeerCtEngine*)calloc(1, sizeof(JoyeerCtEngine));
    if (!eng) return 0;

    os_unfair_lock_lock(&g_ct_lock);
    int64_t handle = 0;
    for (uint32_t i = 0; i < JOYEER_UI_MAX_TEXT_ENGINES; ++i) {
        if (!g_ct_slots[i].occupied) {
            uint32_t gen = g_ct_slots[i].generation + 1u;
            if (gen == 0) gen = 1u;
            g_ct_slots[i].generation = gen;
            g_ct_slots[i].occupied = true;
            g_ct_slots[i].engine = eng;
            handle = ct_encode_handle(i, gen);
            break;
        }
    }
    os_unfair_lock_unlock(&g_ct_lock);

    if (handle == 0) {
        ct_destroy_engine(eng);
    }
    return handle;
}

void joyeer_ui_text_destroy(int64_t engine) {
    uint32_t slot = 0, gen = 0;
    if (!ct_decode_handle(engine, &slot, &gen)) return;

    JoyeerCtEngine* victim = NULL;
    os_unfair_lock_lock(&g_ct_lock);
    if (g_ct_slots[slot].occupied && g_ct_slots[slot].generation == gen) {
        victim = g_ct_slots[slot].engine;
        g_ct_slots[slot].occupied = false;
        g_ct_slots[slot].engine = NULL;
    }
    os_unfair_lock_unlock(&g_ct_lock);

    ct_destroy_engine(victim);
}

int32_t joyeer_ui_text_resolve_font(
    int64_t engine,
    const uint8_t* family_utf8, int64_t family_len,
    uint32_t weight, uint32_t style) {
    if (family_len < 0 || (family_len > 0 && !family_utf8)) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }
    if (style != JOYEER_UI_FONT_STYLE_NORMAL && style != JOYEER_UI_FONT_STYLE_ITALIC) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    os_unfair_lock_lock(&g_ct_lock);
    JoyeerCtEngine* eng = ct_lookup_locked(engine);
    if (!eng) {
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }

    CTFontRef font = ct_create_styled_font(family_utf8, family_len, weight, style);
    if (!font) {
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }
    uint32_t face_id = ct_register_face(eng, font);
    if (face_id == 0) {
        CFRelease(font);
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    for (size_t i = 0; i < eng->font_count; ++i) {
        if (eng->fonts[i].primary_face_id == face_id &&
            eng->fonts[i].weight == weight &&
            eng->fonts[i].style == style) {
            CFRelease(font);
            os_unfair_lock_unlock(&g_ct_lock);
            return (int32_t)(i + 1u);
        }
    }

    if (eng->font_count == eng->font_cap) {
        size_t next_cap = eng->font_cap > 0 ? eng->font_cap * 2u : 8u;
        CtResolvedFont* grown = (CtResolvedFont*)realloc(eng->fonts, next_cap * sizeof(CtResolvedFont));
        if (!grown) {
            CFRelease(font);
            os_unfair_lock_unlock(&g_ct_lock);
            return JOYEER_UI_ERR_PLATFORM;
        }
        eng->fonts = grown;
        eng->font_cap = next_cap;
    }

    eng->fonts[eng->font_count].primary_face_id = face_id;
    eng->fonts[eng->font_count].weight = weight;
    eng->fonts[eng->font_count].style = style;
    eng->fonts[eng->font_count].base_font = font;
    eng->font_count += 1u;
    int32_t font_id = (int32_t)eng->font_count;
    os_unfair_lock_unlock(&g_ct_lock);
    return font_id;
}

int32_t joyeer_ui_text_shape_line(
    int64_t engine,
    int32_t font_id, float font_size_px, float dpi_scale,
    const uint8_t* text_utf8, int64_t text_len,
    uint8_t* out_metrics_16b,
    uint8_t* out_glyphs, int32_t max_glyphs) {
    if (!out_metrics_16b || font_id <= 0 || font_size_px <= 0.0f || dpi_scale <= 0.0f ||
        !isfinite(font_size_px) || !isfinite(dpi_scale) ||
        text_len < 0 || (text_len > 0 && !text_utf8) || max_glyphs < 0 ||
        (max_glyphs > 0 && !out_glyphs)) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    os_unfair_lock_lock(&g_ct_lock);
    JoyeerCtEngine* eng = ct_lookup_locked(engine);
    if (!eng) {
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if ((size_t)font_id > eng->font_count) {
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    CTFontRef base_font = eng->fonts[(size_t)(font_id - 1)].base_font;
    CTFontRef sized_font = CTFontCreateCopyWithAttributes(base_font, (CGFloat)font_size_px, NULL, NULL);
    if (!sized_font) {
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    float max_ascent = (float)CTFontGetAscent(sized_font);
    float max_descent = (float)CTFontGetDescent(sized_font);
    float max_line_gap = (float)CTFontGetLeading(sized_font);

    if (text_len == 0) {
        CFRelease(sized_font);
        ct_write_f32_le(out_metrics_16b + 0, 0.0f);
        ct_write_f32_le(out_metrics_16b + 4, max_ascent);
        ct_write_f32_le(out_metrics_16b + 8, max_descent);
        ct_write_f32_le(out_metrics_16b + 12, max_line_gap);
        os_unfair_lock_unlock(&g_ct_lock);
        return 0;
    }

    UniChar* u16 = NULL;
    uint32_t* u8_offsets = NULL;
    size_t u16_len = 0;
    if (!ct_decode_utf8_to_utf16(text_utf8, text_len, &u16, &u8_offsets, &u16_len)) {
        CFRelease(sized_font);
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    CFStringRef cf_str = CFStringCreateWithCharacters(kCFAllocatorDefault, u16, (CFIndex)u16_len);
    const void* attr_keys[1] = { kCTFontAttributeName };
    const void* attr_vals[1] = { sized_font };
    CFDictionaryRef attrs = CFDictionaryCreate(
        kCFAllocatorDefault, attr_keys, attr_vals, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef attr_str = (cf_str && attrs)
        ? CFAttributedStringCreate(kCFAllocatorDefault, cf_str, attrs)
        : NULL;
    CTLineRef line = attr_str ? CTLineCreateWithAttributedString(attr_str) : NULL;
    if (attr_str) CFRelease(attr_str);
    if (attrs) CFRelease(attrs);
    if (cf_str) CFRelease(cf_str);
    CFRelease(sized_font);

    if (!line) {
        free(u16);
        free(u8_offsets);
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    CFArrayRef runs = CTLineGetGlyphRuns(line);
    CFIndex run_count = runs ? CFArrayGetCount(runs) : 0;

    size_t total = 0;
    for (CFIndex r = 0; r < run_count; ++r) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, r);
        CFIndex gc = CTRunGetGlyphCount(run);
        if (gc > 0) total += (size_t)gc;
    }

    CtShapedGlyph* shaped = total > 0 ? (CtShapedGlyph*)malloc(total * sizeof(CtShapedGlyph)) : NULL;
    if (total > 0 && !shaped) {
        CFRelease(line);
        free(u16);
        free(u8_offsets);
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    size_t out_idx = 0;
    float total_advance = 0.0f;

    for (CFIndex r = 0; r < run_count; ++r) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, r);
        CFIndex gc = CTRunGetGlyphCount(run);
        if (gc <= 0) continue;

        CFDictionaryRef run_attrs = CTRunGetAttributes(run);
        CTFontRef run_font = run_attrs ? (CTFontRef)CFDictionaryGetValue(run_attrs, kCTFontAttributeName) : NULL;
        uint32_t run_face_id = run_font ? ct_register_face(eng, run_font) : eng->fonts[(size_t)(font_id - 1)].primary_face_id;
        if (run_face_id == 0) run_face_id = eng->fonts[(size_t)(font_id - 1)].primary_face_id;

        if (run_font) {
            float a = (float)CTFontGetAscent(run_font);
            float d = (float)CTFontGetDescent(run_font);
            float l = (float)CTFontGetLeading(run_font);
            if (a > max_ascent) max_ascent = a;
            if (d > max_descent) max_descent = d;
            if (l > max_line_gap) max_line_gap = l;
        }

        CGGlyph* glyphs = (CGGlyph*)malloc((size_t)gc * sizeof(CGGlyph));
        CGPoint* positions = (CGPoint*)malloc((size_t)gc * sizeof(CGPoint));
        CGSize* advances = (CGSize*)malloc((size_t)gc * sizeof(CGSize));
        CFIndex* indices = (CFIndex*)malloc((size_t)gc * sizeof(CFIndex));
        if (!glyphs || !positions || !advances || !indices) {
            free(glyphs);
            free(positions);
            free(advances);
            free(indices);
            free(shaped);
            CFRelease(line);
            free(u16);
            free(u8_offsets);
            os_unfair_lock_unlock(&g_ct_lock);
            return JOYEER_UI_ERR_PLATFORM;
        }

        CFRange all = CFRangeMake(0, gc);
        CTRunGetGlyphs(run, all, glyphs);
        CTRunGetPositions(run, all, positions);
        CTRunGetAdvances(run, all, advances);
        CTRunGetStringIndices(run, all, indices);

        for (CFIndex g = 0; g < gc; ++g) {
            CFIndex u16_pos = indices[g];
            uint32_t u8_off = (u16_pos >= 0 && (size_t)u16_pos < u16_len) ? u8_offsets[(size_t)u16_pos] : 0u;
            shaped[out_idx].font_face_id = run_face_id;
            shaped[out_idx].glyph_id = (uint32_t)glyphs[g];
            shaped[out_idx].x = (float)positions[g].x;
            shaped[out_idx].y = (float)(-positions[g].y);
            shaped[out_idx].advance = (float)advances[g].width;
            shaped[out_idx].utf8_offset = u8_off;
            total_advance += (float)advances[g].width;
            out_idx += 1u;
        }

        free(glyphs);
        free(positions);
        free(advances);
        free(indices);
    }

    double typo_width = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
    if (typo_width > (double)total_advance) {
        total_advance = (float)typo_width;
    }

    CFRelease(line);
    free(u16);
    free(u8_offsets);

    ct_write_f32_le(out_metrics_16b + 0, total_advance);
    ct_write_f32_le(out_metrics_16b + 4, max_ascent);
    ct_write_f32_le(out_metrics_16b + 8, max_descent);
    ct_write_f32_le(out_metrics_16b + 12, max_line_gap);

    int32_t result_count = (int32_t)out_idx;
    if (result_count <= max_glyphs && out_glyphs) {
        for (int32_t i = 0; i < result_count; ++i) {
            uint8_t* dst = out_glyphs + (size_t)i * JOYEER_UI_SHAPED_GLYPH_BYTES;
            ct_write_u32_le(dst + 0, shaped[i].font_face_id);
            ct_write_u32_le(dst + 4, shaped[i].glyph_id);
            ct_write_f32_le(dst + 8, shaped[i].x);
            ct_write_f32_le(dst + 12, shaped[i].y);
            ct_write_f32_le(dst + 16, shaped[i].advance);
            ct_write_u32_le(dst + 20, shaped[i].utf8_offset);
        }
    }

    free(shaped);
    os_unfair_lock_unlock(&g_ct_lock);
    return result_count;
}

int32_t joyeer_ui_text_rasterize_glyph(
    int64_t engine,
    uint32_t font_face_id, uint32_t glyph_id,
    float font_size_px, float dpi_scale,
    uint8_t* out_info_16b,
    uint8_t* out_pixels, int32_t out_pixels_cap) {
    if (!out_info_16b || font_face_id == 0 || glyph_id > 0xFFFFu ||
        font_size_px <= 0.0f || dpi_scale <= 0.0f ||
        !isfinite(font_size_px) || !isfinite(dpi_scale) ||
        out_pixels_cap < 0) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    os_unfair_lock_lock(&g_ct_lock);
    JoyeerCtEngine* eng = ct_lookup_locked(engine);
    if (!eng) {
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    CTFontRef base_face = ct_lookup_face(eng, font_face_id);
    if (!base_face) {
        os_unfair_lock_unlock(&g_ct_lock);
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }
    CTFontRef sized = CTFontCreateCopyWithAttributes(
        base_face, (CGFloat)(font_size_px * dpi_scale), NULL, NULL);
    os_unfair_lock_unlock(&g_ct_lock);

    if (!sized) {
        return JOYEER_UI_ERR_PLATFORM;
    }

    CGGlyph gid = (CGGlyph)glyph_id;
    CGRect bbox = CTFontGetBoundingRectsForGlyphs(sized, kCTFontOrientationDefault, &gid, NULL, 1);
    if (bbox.size.width <= 0.0 || bbox.size.height <= 0.0) {
        CFRelease(sized);
        ct_write_u32_le(out_info_16b + 0, 0u);
        ct_write_u32_le(out_info_16b + 4, 0u);
        ct_write_i32_le(out_info_16b + 8, 0);
        ct_write_i32_le(out_info_16b + 12, 0);
        return 0;
    }

    int32_t min_x = (int32_t)floor(bbox.origin.x) - 1;
    int32_t min_y = (int32_t)floor(bbox.origin.y) - 1;
    int32_t max_x = (int32_t)ceil(bbox.origin.x + bbox.size.width) + 1;
    int32_t max_y = (int32_t)ceil(bbox.origin.y + bbox.size.height) + 1;
    if (max_x <= min_x || max_y <= min_y) {
        CFRelease(sized);
        ct_write_u32_le(out_info_16b + 0, 0u);
        ct_write_u32_le(out_info_16b + 4, 0u);
        ct_write_i32_le(out_info_16b + 8, 0);
        ct_write_i32_le(out_info_16b + 12, 0);
        return 0;
    }

    uint32_t width = (uint32_t)(max_x - min_x);
    uint32_t height = (uint32_t)(max_y - min_y);
    int32_t bearing_x = min_x;
    int32_t bearing_y = max_y;

    ct_write_u32_le(out_info_16b + 0, width);
    ct_write_u32_le(out_info_16b + 4, height);
    ct_write_i32_le(out_info_16b + 8, bearing_x);
    ct_write_i32_le(out_info_16b + 12, bearing_y);

    int64_t required64 = (int64_t)width * (int64_t)height;
    if (required64 > INT32_MAX) {
        CFRelease(sized);
        return JOYEER_UI_ERR_PLATFORM;
    }
    int32_t required = (int32_t)required64;
    if (!out_pixels || out_pixels_cap < required) {
        CFRelease(sized);
        return required;
    }

    memset(out_pixels, 0, (size_t)required);
    CGContextRef ctx = CGBitmapContextCreate(
        out_pixels, width, height, 8, width, NULL, (CGBitmapInfo)kCGImageAlphaOnly);
    if (!ctx) {
        CFRelease(sized);
        return JOYEER_UI_ERR_PLATFORM;
    }

    CGContextSetAllowsAntialiasing(ctx, true);
    CGContextSetShouldAntialias(ctx, true);
    CGContextSetAllowsFontSmoothing(ctx, false);
    CGContextSetShouldSmoothFonts(ctx, false);
    CGContextSetAllowsFontSubpixelPositioning(ctx, true);
    CGContextSetShouldSubpixelPositionFonts(ctx, true);
    CGContextSetAlpha(ctx, 1.0);

    CGPoint pos = CGPointMake((CGFloat)(-min_x), (CGFloat)(-min_y));
    CTFontDrawGlyphs(sized, &gid, &pos, 1, ctx);

    CGContextRelease(ctx);
    CFRelease(sized);
    return required;
}

#endif /* __APPLE__ */
