#ifndef JOYEER_RD_CLIENT_NATIVE_H
#define JOYEER_RD_CLIENT_NATIVE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Status codes shared across the remote-desktop Windows Client HAL C ABI.
#define RD_CLIENT_OK                    0
#define RD_CLIENT_ERR_INVALID_ARGUMENT (-1)
#define RD_CLIENT_ERR_INVALID_HANDLE   (-2)
#define RD_CLIENT_ERR_PLATFORM         (-3)
#define RD_CLIENT_ERR_UNSUPPORTED      (-4)
#define RD_CLIENT_ERR_BUFFER_TOO_SMALL (-5)

// Codec identifiers matching JRDP wire capability bits.
#define RD_CLIENT_CODEC_H264 1u
#define RD_CLIENT_CODEC_HEVC 2u

// Creation flags.
#define RD_CLIENT_FLAG_RELATIVE_MOUSE (1u << 0)
#define RD_CLIENT_FLAG_HIDDEN_WINDOW  (1u << 1)

// Event kinds written to out_event_32b (little-endian):
//   [0..3]   uint32_t kind
//   [4..7]   int32_t  x
//   [8..11]  int32_t  y
//   [12..15] uint32_t a
//   [16..19] uint32_t b
//   [20..23] uint32_t c
//   [24..31] uint64_t timestamp_ns
#define RD_CLIENT_EVENT_BYTES            32
#define RD_CLIENT_EVENT_CLOSE_REQUESTED  1u
#define RD_CLIENT_EVENT_RESIZED          2u  // a=logical_w, b=logical_h, c=dpi_scale_milli
#define RD_CLIENT_EVENT_MOUSE_MOVE       3u  // x, y, a=(1 if relative else 0)
#define RD_CLIENT_EVENT_MOUSE_BUTTON     4u  // a=button, b=(1 if pressed else 0)
#define RD_CLIENT_EVENT_MOUSE_WHEEL      5u  // x=delta_x, y=delta_y
#define RD_CLIENT_EVENT_KEY_EVENT        6u  // a=win_vk, b=modifiers, c=(1 if pressed else 0)
#define RD_CLIENT_EVENT_CLIPBOARD_UPDATE 7u

// Creates a Win32 window + D3D11 SwapChain + Media Foundation / D3D11VA hardware decoder.
// Returns a positive generational handle on success, or negative RD_CLIENT_ERR_*.
int64_t joyeer_rd_client_create(
    const uint8_t* title_utf8,
    int64_t title_len,
    uint32_t logical_width,
    uint32_t logical_height,
    uint32_t codec,
    uint32_t flags);

// Deterministically destroys the decoder, swap chain, cursor, and Win32 window.
void joyeer_rd_client_destroy(int64_t handle);

// Pumps Win32 messages and waits up to timeout_ms for queued input/window events.
int32_t joyeer_rd_client_wait_events(int64_t handle, int32_t timeout_ms);

// Pops one 32-byte event record. Returns 1 if an event was written, 0 if empty, < 0 on error.
int32_t joyeer_rd_client_poll_event(int64_t handle, uint8_t* out_event_32b);

// Feeds one Annex-B H.264/HEVC access unit into Media Foundation / D3D11VA and
// presents the decoded GPU surface directly to the DXGI swap chain (zero CPU readback).
int32_t joyeer_rd_client_decode_and_present(
    int64_t handle,
    uint32_t codec,
    bool is_keyframe,
    const uint8_t* annexb_bytes,
    int64_t annexb_len,
    uint64_t capture_ts_ns);

// Replaces the native Win32 hardware cursor from a remote RGBA8 bitmap and hotspot.
int32_t joyeer_rd_client_set_cursor_shape(
    int64_t handle,
    uint32_t width,
    uint32_t height,
    uint32_t hotspot_x,
    uint32_t hotspot_y,
    bool visible,
    const uint8_t* rgba,
    int64_t rgba_len);

// Reads UTF-8 text from the Win32 clipboard. Returns byte count (>= 0) or negative error.
int32_t joyeer_rd_client_get_clipboard_utf8(
    int64_t handle,
    uint8_t* out_utf8,
    int32_t out_cap);

// Writes UTF-8 text to the Win32 clipboard.
int32_t joyeer_rd_client_set_clipboard_utf8(
    int64_t handle,
    const uint8_t* utf8,
    int64_t utf8_len);

#ifdef __cplusplus
}
#endif

#endif // JOYEER_RD_CLIENT_NATIVE_H
