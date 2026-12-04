#include "ui_native.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static DWORD WINAPI wake_thread_proc(LPVOID param) {
    WakeArgs* args = (WakeArgs*)param;
    Sleep(20);
    args->status = joyeer_ui_window_wake_up(args->handle);
    return 0;
}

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

    // 5. Atlas stubs return UNSUPPORTED in M0.
    if (joyeer_ui_atlas_create(win, 1, 256, 256, 1) != JOYEER_UI_ERR_UNSUPPORTED) {
        joyeer_ui_window_destroy(win);
        return fail("atlas_create should return UNSUPPORTED in M0");
    }

    // 6. Cross-thread wake_up wakes wait_events cleanly.
    // Drain any initial queued events first.
    while (joyeer_ui_window_poll_event(win, ev) == 1) {}
    WakeArgs wargs;
    wargs.handle = win;
    wargs.status = -999;
    HANDLE th = CreateThread(NULL, 0, wake_thread_proc, &wargs, 0, NULL);
    if (!th) {
        joyeer_ui_window_destroy(win);
        return fail("CreateThread failed");
    }
    int32_t wait_res = joyeer_ui_window_wait_events(win, 2000);
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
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

    printf("UIOracle passed\n");
    return 0;
}
