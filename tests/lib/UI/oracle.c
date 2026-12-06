#include "ui_native.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <pthread.h>
#include <unistd.h>
#endif

static uint32_t read_u32_le(const uint8_t* src) {
    return (uint32_t)src[0]
        | ((uint32_t)src[1] << 8)
        | ((uint32_t)src[2] << 16)
        | ((uint32_t)src[3] << 24);
}

static void write_f32_le(uint8_t* dst, float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    dst[0] = (uint8_t)(bits & 0xFFu);
    dst[1] = (uint8_t)((bits >> 8) & 0xFFu);
    dst[2] = (uint8_t)((bits >> 16) & 0xFFu);
    dst[3] = (uint8_t)((bits >> 24) & 0xFFu);
}

static int fail(const char* msg) {
    fprintf(stderr, "UIOracle FAIL: %s\n", msg);
    return 1;
}

typedef struct WakeArgs {
    int64_t handle;
    int32_t status;
} WakeArgs;

#ifdef _WIN32
static DWORD WINAPI wake_thread_proc(LPVOID param) {
    WakeArgs* args = (WakeArgs*)param;
    Sleep(20);
    args->status = joyeer_ui_window_wake_up(args->handle);
    return 0;
}
#else
static void* wake_thread_proc(void* param) {
    WakeArgs* args = (WakeArgs*)param;
    usleep(20000);
    args->status = joyeer_ui_window_wake_up(args->handle);
    return NULL;
}
#endif

int main(void) {
    // 1. Invalid arguments and handles must fail deterministically without crashing.
    if (joyeer_ui_window_create((const uint8_t*)"bad", 3, 0, 100, 0) != 0) {
        return fail("zero width window should fail");
    }
    if (joyeer_ui_window_create((const uint8_t*)"bad", 3, 100, -1, 0) != 0) {
        return fail("negative height window should fail");
    }
    joyeer_ui_window_destroy(0);
    joyeer_ui_window_destroy(123456);

    uint8_t metrics[JOYEER_UI_METRICS_BYTES];
    uint8_t ev[JOYEER_UI_EVENT_BYTES];
    if (joyeer_ui_window_metrics(0, metrics) != JOYEER_UI_ERR_INVALID_HANDLE) {
        return fail("metrics on 0 handle must return INVALID_HANDLE");
    }
    if (joyeer_ui_window_metrics(1, NULL) != JOYEER_UI_ERR_INVALID_ARGUMENT) {
        return fail("metrics with NULL buffer must return INVALID_ARGUMENT");
    }
    if (joyeer_ui_window_poll_event(0, ev) != JOYEER_UI_ERR_INVALID_HANDLE) {
        return fail("poll_event on 0 handle must return INVALID_HANDLE");
    }
    if (joyeer_ui_window_wake_up(0) != JOYEER_UI_ERR_INVALID_HANDLE) {
        return fail("wake_up on 0 handle must return INVALID_HANDLE");
    }

    // 2. Float bit roundtrip helper.
    float f = joyeer_ui_bits_to_f32(0x3FC00000u); // 1.5f
    if (fabsf(f - 1.5f) > 1e-6f) {
        return fail("joyeer_ui_bits_to_f32(0x3FC00000) != 1.5f");
    }

    // 3. Create hidden WARP D3D11 + sokol_gfx window.
    const char* title = "Joyeer UI Oracle";
    int64_t win = joyeer_ui_window_create(
        (const uint8_t*)title, (int64_t)strlen(title),
        320, 240,
        JOYEER_UI_WINDOW_RESIZABLE | JOYEER_UI_WINDOW_HIDDEN | JOYEER_UI_WINDOW_SOFTWARE_ADAPTER);
    if (win == 0) {
        return fail("failed to create hidden WARP window");
    }

    if (joyeer_ui_window_metrics(win, metrics) != JOYEER_UI_OK) {
        joyeer_ui_window_destroy(win);
        return fail("metrics failed on valid window");
    }
    uint32_t lw = read_u32_le(metrics + 0);
    uint32_t lh = read_u32_le(metrics + 4);
    uint32_t pw = read_u32_le(metrics + 8);
    uint32_t ph = read_u32_le(metrics + 12);
    float dpi = joyeer_ui_bits_to_f32(read_u32_le(metrics + 16));
    if (lw == 0 || lh == 0 || pw == 0 || ph == 0 || dpi <= 0.0f) {
        joyeer_ui_window_destroy(win);
        return fail("invalid metrics returned");
    }

    // 4. Submit Shadow + Quad frame via sokol_gfx.
    uint8_t shadow[JOYEER_UI_SHADOW_BYTES];
    memset(shadow, 0, sizeof(shadow));
    write_f32_le(shadow + 0, 24.0f);
    write_f32_le(shadow + 4, 24.0f);
    write_f32_le(shadow + 8, 120.0f);
    write_f32_le(shadow + 12, 80.0f);
    write_f32_le(shadow + 32, 0.0f);
    write_f32_le(shadow + 36, 0.0f);
    write_f32_le(shadow + 40, 0.0f);
    write_f32_le(shadow + 44, 0.35f);
    write_f32_le(shadow + 48, 12.0f);
    write_f32_le(shadow + 52, 16.0f);
    write_f32_le(shadow + 56, 0.0f);
    write_f32_le(shadow + 60, 6.0f);

    uint8_t quad[JOYEER_UI_QUAD_BYTES];
    memset(quad, 0, sizeof(quad));
    write_f32_le(quad + 0, 24.0f);
    write_f32_le(quad + 4, 24.0f);
    write_f32_le(quad + 8, 120.0f);
    write_f32_le(quad + 12, 80.0f);
    write_f32_le(quad + 16, 0.0f);
    write_f32_le(quad + 20, 0.0f);
    write_f32_le(quad + 24, (float)pw);
    write_f32_le(quad + 28, (float)ph);
    write_f32_le(quad + 32, 0.2f);
    write_f32_le(quad + 36, 0.45f);
    write_f32_le(quad + 40, 0.9f);
    write_f32_le(quad + 44, 1.0f);
    write_f32_le(quad + 48, 1.0f);
    write_f32_le(quad + 52, 1.0f);
    write_f32_le(quad + 56, 1.0f);
    write_f32_le(quad + 60, 0.8f);
    write_f32_le(quad + 64, 12.0f);
    write_f32_le(quad + 68, 12.0f);
    write_f32_le(quad + 72, 12.0f);
    write_f32_le(quad + 76, 12.0f);
    write_f32_le(quad + 80, 2.0f);
    write_f32_le(quad + 84, 2.0f);
    write_f32_le(quad + 88, 2.0f);
    write_f32_le(quad + 92, 2.0f);

    if (joyeer_ui_frame_submit(win, 0.08f, 0.09f, 0.12f, 1.0f,
            quad, 1, shadow, 1, NULL, 0, NULL, 0) != JOYEER_UI_OK) {
        joyeer_ui_window_destroy(win);
        return fail("frame_submit failed on hidden WARP window");
    }

    // 5. Atlas create, sub-rect upload, and MonochromeSprite + PolychromeSprite submission.
    if (joyeer_ui_atlas_create(win, 0, 256, 256, JOYEER_UI_ATLAS_FORMAT_R8) != JOYEER_UI_ERR_INVALID_ARGUMENT) {
        joyeer_ui_window_destroy(win);
        return fail("atlas_id 0 must be rejected");
    }
    if (joyeer_ui_atlas_create(win, 1, 256, 256, JOYEER_UI_ATLAS_FORMAT_R8) != JOYEER_UI_OK) {
        joyeer_ui_window_destroy(win);
        return fail("R8 atlas_create failed");
    }
    uint8_t tile_r8[16 * 16];
    memset(tile_r8, 220, sizeof(tile_r8));
    if (joyeer_ui_atlas_upload(win, 1, 250, 0, 16, 16, tile_r8, (int64_t)sizeof(tile_r8)) != JOYEER_UI_ERR_INVALID_ARGUMENT) {
        joyeer_ui_window_destroy(win);
        return fail("out-of-bounds atlas_upload must be rejected");
    }
    if (joyeer_ui_atlas_upload(win, 1, 4, 4, 16, 16, tile_r8, (int64_t)sizeof(tile_r8)) != JOYEER_UI_OK ||
        joyeer_ui_atlas_upload(win, 1, 48, 24, 16, 16, tile_r8, (int64_t)sizeof(tile_r8)) != JOYEER_UI_OK ||
        joyeer_ui_atlas_upload(win, 1, 0, 0, 8, 8, tile_r8, 64) != JOYEER_UI_OK) {
        joyeer_ui_window_destroy(win);
        return fail("R8 batched atlas_upload failed");
    }
    if (joyeer_ui_atlas_create(win, 2, 128, 128, JOYEER_UI_ATLAS_FORMAT_BGRA8) != JOYEER_UI_OK) {
        joyeer_ui_window_destroy(win);
        return fail("BGRA8 atlas_create failed");
    }
    uint8_t tile_bgra[8 * 8 * 4];
    memset(tile_bgra, 255, sizeof(tile_bgra));
    if (joyeer_ui_atlas_upload(win, 2, 2, 2, 8, 8, tile_bgra, (int64_t)sizeof(tile_bgra)) != JOYEER_UI_OK) {
        joyeer_ui_window_destroy(win);
        return fail("BGRA8 atlas_upload failed");
    }

    uint8_t mono[JOYEER_UI_MONO_SPRITE_BYTES];
    memset(mono, 0, sizeof(mono));
    write_f32_le(mono + 0, 32.0f);
    write_f32_le(mono + 4, 32.0f);
    write_f32_le(mono + 8, 16.0f);
    write_f32_le(mono + 12, 16.0f);
    write_f32_le(mono + 32, 4.0f / 256.0f);
    write_f32_le(mono + 36, 4.0f / 256.0f);
    write_f32_le(mono + 40, 20.0f / 256.0f);
    write_f32_le(mono + 44, 20.0f / 256.0f);
    write_f32_le(mono + 48, 1.0f);
    write_f32_le(mono + 52, 1.0f);
    write_f32_le(mono + 56, 1.0f);
    write_f32_le(mono + 60, 1.0f);

    uint8_t poly[JOYEER_UI_POLY_SPRITE_BYTES];
    memcpy(poly, mono, sizeof(poly));
    write_f32_le(poly + 32, 2.0f / 128.0f);
    write_f32_le(poly + 36, 2.0f / 128.0f);
    write_f32_le(poly + 40, 10.0f / 128.0f);
    write_f32_le(poly + 44, 10.0f / 128.0f);

    if (joyeer_ui_frame_submit(win, 0.08f, 0.09f, 0.12f, 1.0f,
            quad, 1, shadow, 1, mono, 1, poly, 1) != JOYEER_UI_OK ||
        joyeer_ui_frame_submit(win, 0.08f, 0.09f, 0.12f, 1.0f,
            quad, 1, shadow, 1, mono, 1, poly, 1) != JOYEER_UI_OK) {
        joyeer_ui_window_destroy(win);
        return fail("frame_submit with Mono/Poly sprites failed on hidden WARP window");
    }

    // 6. Cross-thread wake_up wakes wait_events cleanly.
    // Drain any initial queued events first.
    while (joyeer_ui_window_poll_event(win, ev) == 1) {}
    WakeArgs wargs;
    wargs.handle = win;
    wargs.status = -999;
#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, wake_thread_proc, &wargs, 0, NULL);
    if (!th) {
        joyeer_ui_window_destroy(win);
        return fail("CreateThread failed");
    }
    int32_t wait_res = joyeer_ui_window_wait_events(win, 2000);
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
#else
    pthread_t th;
    if (pthread_create(&th, NULL, wake_thread_proc, &wargs) != 0) {
        joyeer_ui_window_destroy(win);
        return fail("pthread_create failed");
    }
    int32_t wait_res = joyeer_ui_window_wait_events(win, 2000);
    pthread_join(th, NULL);
#endif
    if (wargs.status != JOYEER_UI_OK || wait_res != 1) {
        joyeer_ui_window_destroy(win);
        return fail("cross-thread wake_up did not wake wait_events");
    }
    bool saw_wake = false;
    while (joyeer_ui_window_poll_event(win, ev) == 1) {
        if (read_u32_le(ev + 0) == JOYEER_UI_EVENT_WAKE_UP) {
            saw_wake = true;
        }
    }
    if (!saw_wake) {
        joyeer_ui_window_destroy(win);
        return fail("WakeUp event was not delivered to ring buffer");
    }

    // 6b. Async completed-task queue FIFO + invalid handle safety.
    if (joyeer_ui_window_poll_completed_task(win) != 0) {
        joyeer_ui_window_destroy(win);
        return fail("completed task queue should initially be empty");
    }
    if (joyeer_ui_window_complete_task(win, 0) != JOYEER_UI_ERR_INVALID_ARGUMENT) {
        joyeer_ui_window_destroy(win);
        return fail("task_id 0 must be rejected");
    }
    if (joyeer_ui_window_complete_task(win, 101) != JOYEER_UI_OK ||
        joyeer_ui_window_complete_task(win, 202) != JOYEER_UI_OK) {
        joyeer_ui_window_destroy(win);
        return fail("complete_task failed");
    }
    if (joyeer_ui_window_poll_completed_task(win) != 101 ||
        joyeer_ui_window_poll_completed_task(win) != 202 ||
        joyeer_ui_window_poll_completed_task(win) != 0) {
        joyeer_ui_window_destroy(win);
        return fail("completed task queue FIFO mismatch");
    }

    // 7. Generational handle invalidation: double destroy + stale wake_up.
    int64_t stale = win;
    joyeer_ui_window_destroy(win);
    joyeer_ui_window_destroy(stale); // idempotent
    if (joyeer_ui_window_wake_up(stale) != JOYEER_UI_ERR_INVALID_HANDLE) {
        return fail("wake_up on destroyed handle must return INVALID_HANDLE");
    }
    if (joyeer_ui_window_metrics(stale, metrics) != JOYEER_UI_ERR_INVALID_HANDLE) {
        return fail("metrics on destroyed handle must return INVALID_HANDLE");
    }

    // 8. Creating a second window reuses slot 0 with a new generation; old handle stays invalid.
    int64_t win2 = joyeer_ui_window_create(
        (const uint8_t*)title, (int64_t)strlen(title),
        200, 150,
        JOYEER_UI_WINDOW_HIDDEN | JOYEER_UI_WINDOW_SOFTWARE_ADAPTER);
    if (win2 == 0 || win2 == stale) {
        if (win2 != 0) joyeer_ui_window_destroy(win2);
        return fail("new window must have distinct generational handle");
    }
    if (joyeer_ui_window_wake_up(stale) != JOYEER_UI_ERR_INVALID_HANDLE) {
        joyeer_ui_window_destroy(win2);
        return fail("stale handle must stay invalid after slot reuse");
    }
    joyeer_ui_window_destroy(win2);

    // 9. DirectWrite text engine: lifecycle, font resolution, mixed Latin + CJK shaping, rasterization.
    joyeer_ui_text_destroy(0);
    joyeer_ui_text_destroy(987654);
    uint8_t text_metrics[JOYEER_UI_TEXT_METRICS_BYTES];
    uint8_t glyph_info[JOYEER_UI_GLYPH_INFO_BYTES];
    if (joyeer_ui_text_resolve_font(0, NULL, 0, 400, 0) != JOYEER_UI_ERR_INVALID_HANDLE) {
        return fail("resolve_font on 0 handle must return INVALID_HANDLE");
    }
    int64_t text_eng = joyeer_ui_text_create();
    if (text_eng == 0) {
        return fail("failed to create DirectWrite text engine");
    }
    int32_t sys_font = joyeer_ui_text_resolve_font(text_eng, NULL, 0, 400, JOYEER_UI_FONT_STYLE_NORMAL);
    int32_t bold_font = joyeer_ui_text_resolve_font(text_eng, (const uint8_t*)"Segoe UI", 8, 700, JOYEER_UI_FONT_STYLE_NORMAL);
    if (sys_font <= 0 || bold_font <= 0) {
        joyeer_ui_text_destroy(text_eng);
        return fail("resolve_font failed for system / Segoe UI font");
    }

    // Empty line returns 0 glyphs with positive vertical metrics.
    int32_t empty_count = joyeer_ui_text_shape_line(
        text_eng, sys_font, 16.0f, 1.0f, (const uint8_t*)"", 0, text_metrics, NULL, 0);
    if (empty_count != 0) {
        joyeer_ui_text_destroy(text_eng);
        return fail("empty line must produce 0 glyphs");
    }
    float empty_ascent = joyeer_ui_bits_to_f32(read_u32_le(text_metrics + 4));
    if (empty_ascent <= 0.0f) {
        joyeer_ui_text_destroy(text_eng);
        return fail("empty line must still report positive ascent");
    }

    // Mixed Latin + CJK ("Hello 世界"): UTF-8 bytes 48 65 6C 6C 6F 20 E4 B8 96 E7 95 8C.
    static const uint8_t mixed_utf8[] = {
        'H', 'e', 'l', 'l', 'o', ' ',
        0xE4, 0xB8, 0x96, // 世
        0xE7, 0x95, 0x8C  // 界
    };
    // First pass with max_glyphs = 2 forces caller-retry sizing.
    uint8_t small_glyphs[2 * JOYEER_UI_SHAPED_GLYPH_BYTES];
    int32_t total_glyphs = joyeer_ui_text_shape_line(
        text_eng, sys_font, 16.0f, 1.5f,
        mixed_utf8, (int64_t)sizeof(mixed_utf8),
        text_metrics, small_glyphs, 2);
    if (total_glyphs < 8) {
        joyeer_ui_text_destroy(text_eng);
        return fail("mixed Latin+CJK line should produce at least 8 glyphs");
    }
    uint8_t* glyphs = (uint8_t*)malloc((size_t)total_glyphs * JOYEER_UI_SHAPED_GLYPH_BYTES);
    if (!glyphs) {
        joyeer_ui_text_destroy(text_eng);
        return fail("malloc failed for glyphs");
    }
    int32_t written_glyphs = joyeer_ui_text_shape_line(
        text_eng, sys_font, 16.0f, 1.5f,
        mixed_utf8, (int64_t)sizeof(mixed_utf8),
        text_metrics, glyphs, total_glyphs);
    if (written_glyphs != total_glyphs) {
        free(glyphs);
        joyeer_ui_text_destroy(text_eng);
        return fail("second pass glyph count mismatch");
    }
    float line_adv = joyeer_ui_bits_to_f32(read_u32_le(text_metrics + 0));
    if (line_adv <= 0.0f) {
        free(glyphs);
        joyeer_ui_text_destroy(text_eng);
        return fail("shaped line advance must be positive");
    }
    // Verify cluster UTF-8 offsets are monotonic and CJK glyph has valid face_id + rasterizes cleanly.
    uint32_t prev_off = 0;
    uint32_t latin_face = read_u32_le(glyphs + 0);
    uint32_t latin_gid = read_u32_le(glyphs + 4);
    uint32_t cjk_face = read_u32_le(glyphs + (size_t)(total_glyphs - 1) * JOYEER_UI_SHAPED_GLYPH_BYTES + 0);
    uint32_t cjk_gid = read_u32_le(glyphs + (size_t)(total_glyphs - 1) * JOYEER_UI_SHAPED_GLYPH_BYTES + 4);
    for (int32_t i = 0; i < total_glyphs; ++i) {
        uint32_t off = read_u32_le(glyphs + (size_t)i * JOYEER_UI_SHAPED_GLYPH_BYTES + 20);
        if (off < prev_off || off >= (uint32_t)sizeof(mixed_utf8)) {
            free(glyphs);
            joyeer_ui_text_destroy(text_eng);
            return fail("shaped glyph utf8_offset out of range or non-monotonic");
        }
        prev_off = off;
    }
    free(glyphs);

    if (latin_face == 0 || cjk_face == 0) {
        joyeer_ui_text_destroy(text_eng);
        return fail("shaped glyphs must have non-zero font_face_id");
    }

    // Two-pass rasterization for Latin glyph ('H') and CJK glyph ('界') at 2.0x DPI.
    int32_t req_latin = joyeer_ui_text_rasterize_glyph(
        text_eng, latin_face, latin_gid, 16.0f, 2.0f, glyph_info, NULL, 0);
    if (req_latin <= 0) {
        joyeer_ui_text_destroy(text_eng);
        return fail("Latin glyph 'H' should rasterize to non-empty bitmap");
    }
    uint8_t* latin_px = (uint8_t*)malloc((size_t)req_latin);
    int32_t got_latin = joyeer_ui_text_rasterize_glyph(
        text_eng, latin_face, latin_gid, 16.0f, 2.0f, glyph_info, latin_px, req_latin);
    bool latin_has_ink = false;
    for (int32_t i = 0; i < got_latin; ++i) {
        if (latin_px[i] > 0) { latin_has_ink = true; break; }
    }
    free(latin_px);
    if (got_latin != req_latin || !latin_has_ink) {
        joyeer_ui_text_destroy(text_eng);
        return fail("Latin glyph bitmap missing ink pixels");
    }

    int32_t req_cjk = joyeer_ui_text_rasterize_glyph(
        text_eng, cjk_face, cjk_gid, 16.0f, 2.0f, glyph_info, NULL, 0);
    if (req_cjk <= 0) {
        joyeer_ui_text_destroy(text_eng);
        return fail("CJK glyph should rasterize to non-empty bitmap");
    }
    uint8_t* cjk_px = (uint8_t*)malloc((size_t)req_cjk);
    int32_t got_cjk = joyeer_ui_text_rasterize_glyph(
        text_eng, cjk_face, cjk_gid, 16.0f, 2.0f, glyph_info, cjk_px, req_cjk);
    bool cjk_has_ink = false;
    for (int32_t i = 0; i < got_cjk; ++i) {
        if (cjk_px[i] > 0) { cjk_has_ink = true; break; }
    }
    free(cjk_px);
    if (got_cjk != req_cjk || !cjk_has_ink) {
        joyeer_ui_text_destroy(text_eng);
        return fail("CJK glyph bitmap missing ink pixels");
    }

    // Stale text handle must be rejected after destroy.
    int64_t stale_text = text_eng;
    joyeer_ui_text_destroy(text_eng);
    joyeer_ui_text_destroy(stale_text);
    if (joyeer_ui_text_resolve_font(stale_text, NULL, 0, 400, 0) != JOYEER_UI_ERR_INVALID_HANDLE) {
        return fail("resolve_font on destroyed text engine must return INVALID_HANDLE");
    }

    printf("UIOracle passed\n");
    return 0;
}
