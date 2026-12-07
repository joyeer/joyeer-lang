#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "rd_client_native.h"

#include <windows.h>
#include <windowsx.h>
#include <d3d10.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <wmcodecdsp.h>

#include <new>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "wmcodecdspuuid.lib")

namespace {

constexpr uint32_t kMaxClientSessions = 8;
constexpr uint32_t kEventQueueCap = 512;

constexpr uint32_t kModShift    = 1u << 0;
constexpr uint32_t kModCtrl     = 1u << 1;
constexpr uint32_t kModAlt      = 1u << 2;
constexpr uint32_t kModMeta     = 1u << 3;
constexpr uint32_t kModCapsLock = 1u << 4;

constexpr uint32_t kMouseLeft    = 0u;
constexpr uint32_t kMouseRight   = 1u;
constexpr uint32_t kMouseMiddle  = 2u;
constexpr uint32_t kMouseBack    = 3u;
constexpr uint32_t kMouseForward = 4u;

inline void write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void write_i32_le(uint8_t* dst, int32_t v) {
    write_u32_le(dst, static_cast<uint32_t>(v));
}

inline void write_u64_le(uint8_t* dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
    }
}

uint64_t monotonic_ns() {
    static LARGE_INTEGER freq = {};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    if (freq.QuadPart == 0) return 0;
    uint64_t q = static_cast<uint64_t>(now.QuadPart);
    uint64_t f = static_cast<uint64_t>(freq.QuadPart);
    return (q / f) * 1000000000ULL + ((q % f) * 1000000000ULL) / f;
}

uint32_t query_win_modifiers() {
    uint32_t mods = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= kModShift;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= kModCtrl;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= kModAlt;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) mods |= kModMeta;
    if (GetKeyState(VK_CAPITAL) & 0x0001) mods |= kModCapsLock;
    return mods;
}

template <typename T>
void safe_release(T*& ptr) {
    if (ptr != nullptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

struct EventRecord {
    uint8_t bytes[RD_CLIENT_EVENT_BYTES];
};

struct RdClientSession {
    volatile LONG ref_count = 1;
    HWND hwnd = nullptr;
    uint32_t logical_width = 1280;
    uint32_t logical_height = 720;
    uint32_t physical_width = 1280;
    uint32_t physical_height = 720;
    uint32_t dpi_scale_milli = 1000;
    uint32_t codec = RD_CLIENT_CODEC_H264;
    uint32_t flags = 0;
    bool swapchain_dirty = false;

    SRWLOCK render_lock = SRWLOCK_INIT;
    HCURSOR custom_cursor = nullptr;
    bool cursor_visible = true;

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain1* swapchain = nullptr;
    ID3D11VideoDevice* video_device = nullptr;
    ID3D11VideoContext* video_context = nullptr;
    ID3D11VideoProcessorEnumerator* vp_enum = nullptr;
    ID3D11VideoProcessor* vp = nullptr;
    uint32_t vp_in_w = 0;
    uint32_t vp_in_h = 0;
    uint32_t vp_out_w = 0;
    uint32_t vp_out_h = 0;

    IMFDXGIDeviceManager* dxgi_manager = nullptr;
    UINT dxgi_reset_token = 0;
    IMFTransform* decoder = nullptr;
    bool mf_started = false;
    bool decoder_configured = false;
    bool dxva_enabled = false;
    uint32_t decoded_width = 0;
    uint32_t decoded_height = 0;

    SRWLOCK event_lock = SRWLOCK_INIT;
    EventRecord events[kEventQueueCap];
    uint32_t event_head = 0;
    uint32_t event_count = 0;
};

struct ClientSlot {
    uint32_t generation = 0;
    bool occupied = false;
    RdClientSession* session = nullptr;
};

SRWLOCK g_client_table_lock = SRWLOCK_INIT;
ClientSlot g_client_slots[kMaxClientSessions];
bool g_wndclass_registered = false;
constexpr wchar_t kWndClassName[] = L"JoyeerRemoteDesktopClientWindow";

int64_t encode_handle(uint32_t slot, uint32_t gen) {
    return (static_cast<int64_t>(gen) << 16) | static_cast<int64_t>(slot + 1u);
}

bool decode_handle(int64_t handle, uint32_t* out_slot, uint32_t* out_gen) {
    if (handle <= 0) return false;
    uint32_t slot_plus_one = static_cast<uint32_t>(handle & 0xFFFF);
    uint32_t gen = static_cast<uint32_t>((static_cast<uint64_t>(handle) >> 16) & 0xFFFFFFFFu);
    if (slot_plus_one == 0 || slot_plus_one > kMaxClientSessions || gen == 0) return false;
    *out_slot = slot_plus_one - 1u;
    *out_gen = gen;
    return true;
}

void destroy_session_resources(RdClientSession* s);

void release_session(RdClientSession* s) {
    if (s == nullptr) return;
    if (InterlockedDecrement(&s->ref_count) == 0) {
        destroy_session_resources(s);
    }
}

RdClientSession* acquire_session(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!decode_handle(handle, &slot, &gen)) return nullptr;
    AcquireSRWLockShared(&g_client_table_lock);
    RdClientSession* s = nullptr;
    if (g_client_slots[slot].occupied && g_client_slots[slot].generation == gen) {
        s = g_client_slots[slot].session;
        if (s != nullptr) {
            InterlockedIncrement(&s->ref_count);
        }
    }
    ReleaseSRWLockShared(&g_client_table_lock);
    return s;
}

void push_event(RdClientSession* s, uint32_t kind, int32_t x, int32_t y,
                uint32_t a, uint32_t b, uint32_t c) {
    EventRecord rec = {};
    write_u32_le(rec.bytes + 0, kind);
    write_i32_le(rec.bytes + 4, x);
    write_i32_le(rec.bytes + 8, y);
    write_u32_le(rec.bytes + 12, a);
    write_u32_le(rec.bytes + 16, b);
    write_u32_le(rec.bytes + 20, c);
    write_u64_le(rec.bytes + 24, monotonic_ns());

    AcquireSRWLockExclusive(&s->event_lock);
    if (s->event_count == kEventQueueCap) {
        s->event_head = (s->event_head + 1u) % kEventQueueCap;
        s->event_count -= 1u;
    }
    uint32_t tail = (s->event_head + s->event_count) % kEventQueueCap;
    s->events[tail] = rec;
    s->event_count += 1u;
    ReleaseSRWLockExclusive(&s->event_lock);
}

void release_video_processor(RdClientSession* s) {
    safe_release(s->vp);
    safe_release(s->vp_enum);
    s->vp_in_w = 0;
    s->vp_in_h = 0;
    s->vp_out_w = 0;
    s->vp_out_h = 0;
}

bool ensure_video_processor(RdClientSession* s, uint32_t in_w, uint32_t in_h,
                            uint32_t out_w, uint32_t out_h) {
    if (s->video_device == nullptr || s->video_context == nullptr) return false;
    if (s->vp != nullptr && s->vp_in_w == in_w && s->vp_in_h == in_h &&
        s->vp_out_w == out_w && s->vp_out_h == out_h) {
        return true;
    }
    release_video_processor(s);

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc = {};
    desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    desc.InputFrameRate.Numerator = 60;
    desc.InputFrameRate.Denominator = 1;
    desc.InputWidth = in_w;
    desc.InputHeight = in_h;
    desc.OutputFrameRate.Numerator = 60;
    desc.OutputFrameRate.Denominator = 1;
    desc.OutputWidth = out_w;
    desc.OutputHeight = out_h;
    desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    if (FAILED(s->video_device->CreateVideoProcessorEnumerator(&desc, &s->vp_enum))) {
        return false;
    }
    if (FAILED(s->video_device->CreateVideoProcessor(s->vp_enum, 0, &s->vp))) {
        release_video_processor(s);
        return false;
    }
    s->vp_in_w = in_w;
    s->vp_in_h = in_h;
    s->vp_out_w = out_w;
    s->vp_out_h = out_h;
    return true;
}

bool init_d3d11(RdClientSession* s) {
    UINT create_flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        create_flags,
        levels,
        2,
        D3D11_SDK_VERSION,
        &s->device,
        &chosen,
        &s->context);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels,
            2,
            D3D11_SDK_VERSION,
            &s->device,
            &chosen,
            &s->context);
        if (FAILED(hr)) return false;
    }

    ID3D10Multithread* mt = nullptr;
    if (SUCCEEDED(s->device->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void**>(&mt)))) {
        mt->SetMultithreadProtected(TRUE);
        mt->Release();
    }

    s->device->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void**>(&s->video_device));
    s->context->QueryInterface(__uuidof(ID3D11VideoContext), reinterpret_cast<void**>(&s->video_context));

    IDXGIDevice* dxgi_dev = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;
    if (FAILED(s->device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_dev)))) {
        return false;
    }
    if (FAILED(dxgi_dev->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory)))) {
        safe_release(adapter);
        safe_release(dxgi_dev);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 sc_desc = {};
    sc_desc.Width = s->physical_width;
    sc_desc.Height = s->physical_height;
    sc_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sc_desc.SampleDesc.Count = 1;
    sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.BufferCount = 2;
    sc_desc.Scaling = DXGI_SCALING_STRETCH;
    sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc_desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    hr = factory->CreateSwapChainForHwnd(s->device, s->hwnd, &sc_desc, nullptr, nullptr, &s->swapchain);
    safe_release(factory);
    safe_release(adapter);
    safe_release(dxgi_dev);
    return SUCCEEDED(hr);
}

bool configure_decoder_output_type(RdClientSession* s) {
    if (s->decoder == nullptr) return false;
    for (DWORD idx = 0;; ++idx) {
        IMFMediaType* out_type = nullptr;
        HRESULT hr = s->decoder->GetOutputAvailableType(0, idx, &out_type);
        if (FAILED(hr)) break;
        GUID sub = {};
        out_type->GetGUID(MF_MT_SUBTYPE, &sub);
        if (sub == MFVideoFormat_NV12) {
            hr = s->decoder->SetOutputType(0, out_type, 0);
            out_type->Release();
            if (SUCCEEDED(hr)) {
                IMFMediaType* cur = nullptr;
                if (SUCCEEDED(s->decoder->GetOutputCurrentType(0, &cur))) {
                    UINT32 w = 0, h = 0;
                    if (SUCCEEDED(MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
                        s->decoded_width = w;
                        s->decoded_height = h;
                    }
                    cur->Release();
                }
                return true;
            }
        } else {
            out_type->Release();
        }
    }
    return false;
}

bool init_mf_decoder(RdClientSession* s, uint32_t codec) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    safe_release(s->decoder);
    s->decoder_configured = false;
    s->codec = codec;

    if (!s->mf_started) {
        if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return false;
        s->mf_started = true;
    }

    if (s->dxgi_manager == nullptr && s->device != nullptr) {
        if (SUCCEEDED(MFCreateDXGIDeviceManager(&s->dxgi_reset_token, &s->dxgi_manager))) {
            s->dxgi_manager->ResetDevice(s->device, s->dxgi_reset_token);
        }
    }

    GUID in_subtype = (codec == RD_CLIENT_CODEC_HEVC) ? MFVideoFormat_HEVC : MFVideoFormat_H264;
    if (codec == RD_CLIENT_CODEC_H264) {
        CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&s->decoder));
    }
    if (s->decoder == nullptr) {
        MFT_REGISTER_TYPE_INFO in_info = {MFMediaType_Video, in_subtype};
        IMFActivate** activates = nullptr;
        UINT32 count = 0;
        // Restrict to synchronous MFTs for the synchronous ProcessInput/ProcessOutput loop.
        HRESULT hr = MFTEnumEx(
            MFT_CATEGORY_VIDEO_DECODER,
            MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
            &in_info,
            nullptr,
            &activates,
            &count);
        if (SUCCEEDED(hr) && count > 0) {
            activates[0]->ActivateObject(IID_PPV_ARGS(&s->decoder));
        }
        if (activates != nullptr) {
            for (UINT32 i = 0; i < count; ++i) activates[i]->Release();
            CoTaskMemFree(activates);
        }
    }
    if (s->decoder == nullptr) return false;

    IMFAttributes* attrs = nullptr;
    if (SUCCEEDED(s->decoder->GetAttributes(&attrs))) {
        attrs->SetUINT32(CODECAPI_AVLowLatencyMode, TRUE);
        attrs->SetUINT32(MF_SA_D3D11_AWARE, TRUE);
        attrs->Release();
    }

    if (s->dxgi_manager != nullptr) {
        HRESULT d3d_hr = s->decoder->ProcessMessage(
            MFT_MESSAGE_SET_D3D_MANAGER,
            reinterpret_cast<ULONG_PTR>(s->dxgi_manager));
        s->dxva_enabled = SUCCEEDED(d3d_hr);
    }

    IMFMediaType* in_type = nullptr;
    if (FAILED(MFCreateMediaType(&in_type))) return false;
    in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in_type->SetGUID(MF_MT_SUBTYPE, in_subtype);
    MFSetAttributeSize(in_type, MF_MT_FRAME_SIZE, s->physical_width, s->physical_height);
    MFSetAttributeRatio(in_type, MF_MT_FRAME_RATE, 60, 1);
    HRESULT hr = s->decoder->SetInputType(0, in_type, 0);
    in_type->Release();
    if (FAILED(hr)) return false;

    configure_decoder_output_type(s);
    s->decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    s->decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    s->decoder_configured = true;
    return true;
}

bool present_decoded_sample(RdClientSession* s, IMFSample* sample) {
    if (s->swapchain == nullptr || s->device == nullptr || s->context == nullptr) return false;
    AcquireSRWLockExclusive(&s->render_lock);
    bool dirty = s->swapchain_dirty;
    uint32_t target_w = s->physical_width;
    uint32_t target_h = s->physical_height;
    if (dirty && target_w > 0 && target_h > 0) {
        s->swapchain_dirty = false;
    }
    ReleaseSRWLockExclusive(&s->render_lock);

    if (dirty && target_w > 0 && target_h > 0) {
        release_video_processor(s);
        s->swapchain->ResizeBuffers(0, target_w, target_h, DXGI_FORMAT_UNKNOWN, 0);
    }

    IMFMediaBuffer* buf = nullptr;
    if (FAILED(sample->GetBufferByIndex(0, &buf))) return false;

    ID3D11Texture2D* src_tex = nullptr;
    UINT subresource = 0;
    bool owned_staging = false;

    IMFDXGIBuffer* dxgi_buf = nullptr;
    if (SUCCEEDED(buf->QueryInterface(__uuidof(IMFDXGIBuffer), reinterpret_cast<void**>(&dxgi_buf)))) {
        if (SUCCEEDED(dxgi_buf->GetResource(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&src_tex)))) {
            dxgi_buf->GetSubresourceIndex(&subresource);
        }
        dxgi_buf->Release();
    }

    // Fallback: if decoder returned a CPU NV12 buffer, upload to an NV12 GPU texture.
    if (src_tex == nullptr && s->decoded_width > 0 && s->decoded_height > 0) {
        BYTE* raw = nullptr;
        DWORD max_len = 0, cur_len = 0;
        if (SUCCEEDED(buf->Lock(&raw, &max_len, &cur_len)) && raw != nullptr) {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = s->decoded_width;
            td.Height = s->decoded_height;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_NV12;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_DECODER;
            D3D11_SUBRESOURCE_DATA init = {};
            init.pSysMem = raw;
            init.SysMemPitch = s->decoded_width;
            if (SUCCEEDED(s->device->CreateTexture2D(&td, &init, &src_tex))) {
                owned_staging = true;
            }
            buf->Unlock();
        }
    }
    buf->Release();
    if (src_tex == nullptr) return false;

    D3D11_TEXTURE2D_DESC src_desc = {};
    src_tex->GetDesc(&src_desc);

    ID3D11Texture2D* backbuf = nullptr;
    HRESULT hr = s->swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backbuf));
    if (FAILED(hr) || backbuf == nullptr) {
        src_tex->Release();
        return false;
    }

    D3D11_TEXTURE2D_DESC dst_desc = {};
    backbuf->GetDesc(&dst_desc);

    bool ok = false;
    if (ensure_video_processor(s, src_desc.Width, src_desc.Height, dst_desc.Width, dst_desc.Height)) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd = {};
        ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        ivd.Texture2D.ArraySlice = subresource;

        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd = {};
        ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;

        ID3D11VideoProcessorInputView* in_view = nullptr;
        ID3D11VideoProcessorOutputView* out_view = nullptr;
        if (SUCCEEDED(s->video_device->CreateVideoProcessorInputView(src_tex, s->vp_enum, &ivd, &in_view)) &&
            SUCCEEDED(s->video_device->CreateVideoProcessorOutputView(backbuf, s->vp_enum, &ovd, &out_view))) {
            D3D11_VIDEO_PROCESSOR_STREAM stream = {};
            stream.Enable = TRUE;
            stream.pInputSurface = in_view;
            if (SUCCEEDED(s->video_context->VideoProcessorBlt(s->vp, out_view, 0, 1, &stream))) {
                s->swapchain->Present(0, 0);
                ok = true;
            }
        }
        safe_release(out_view);
        safe_release(in_view);
    }

    (void)owned_staging;
    backbuf->Release();
    src_tex->Release();
    return ok;
}

LRESULT CALLBACK rd_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    RdClientSession* s = reinterpret_cast<RdClientSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    if (s == nullptr) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
        case WM_CLOSE:
            push_event(s, RD_CLIENT_EVENT_CLOSE_REQUESTED, 0, 0, 0, 0, 0);
            return 0;

        case WM_SIZE: {
            UINT pw = LOWORD(lparam);
            UINT ph = HIWORD(lparam);
            if (pw > 0 && ph > 0) {
                AcquireSRWLockExclusive(&s->render_lock);
                s->physical_width = pw;
                s->physical_height = ph;
                s->swapchain_dirty = true;
                ReleaseSRWLockExclusive(&s->render_lock);
                UINT dpi = GetDpiForWindow(hwnd);
                if (dpi == 0) dpi = 96;
                s->dpi_scale_milli = (dpi * 1000u + 48u) / 96u;
                s->logical_width = (pw * 1000u) / s->dpi_scale_milli;
                s->logical_height = (ph * 1000u) / s->dpi_scale_milli;
                push_event(s, RD_CLIENT_EVENT_RESIZED, 0, 0,
                           s->logical_width, s->logical_height, s->dpi_scale_milli);
            }
            return 0;
        }

        case WM_DPICHANGED: {
            UINT dpi = HIWORD(wparam);
            if (dpi == 0) dpi = 96;
            s->dpi_scale_milli = (dpi * 1000u + 48u) / 96u;
            const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
            if (suggested != nullptr) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lparam) == HTCLIENT) {
                AcquireSRWLockShared(&s->render_lock);
                if (!s->cursor_visible) {
                    SetCursor(nullptr);
                } else if (s->custom_cursor != nullptr) {
                    SetCursor(s->custom_cursor);
                } else {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                }
                ReleaseSRWLockShared(&s->render_lock);
                return TRUE;
            }
            break;

        case WM_CLIPBOARDUPDATE:
            push_event(s, RD_CLIENT_EVENT_CLIPBOARD_UPDATE, 0, 0, 0, 0, 0);
            return 0;

        case WM_INPUT: {
            UINT size = 0;
            GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
            if (size > 0 && size <= 256) {
                uint8_t raw_buf[256];
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT,
                                    raw_buf, &size, sizeof(RAWINPUTHEADER)) == size) {
                    const RAWINPUT* ri = reinterpret_cast<const RAWINPUT*>(raw_buf);
                    if (ri->header.dwType == RIM_TYPEMOUSE) {
                        const RAWMOUSE& rm = ri->data.mouse;
                        if ((s->flags & RD_CLIENT_FLAG_RELATIVE_MOUSE) != 0u &&
                            (rm.usFlags & MOUSE_MOVE_ABSOLUTE) == 0u &&
                            (rm.lLastX != 0 || rm.lLastY != 0)) {
                            push_event(s, RD_CLIENT_EVENT_MOUSE_MOVE, rm.lLastX, rm.lLastY, 1u, 0, 0);
                        }
                    }
                }
            }
            break;
        }

        case WM_MOUSEMOVE:
            if ((s->flags & RD_CLIENT_FLAG_RELATIVE_MOUSE) == 0u) {
                int32_t px = GET_X_LPARAM(lparam);
                int32_t py = GET_Y_LPARAM(lparam);
                uint32_t scale = s->dpi_scale_milli >= 500u ? s->dpi_scale_milli : 1000u;
                int32_t lx = static_cast<int32_t>((static_cast<int64_t>(px) * 1000LL) / static_cast<int64_t>(scale));
                int32_t ly = static_cast<int32_t>((static_cast<int64_t>(py) * 1000LL) / static_cast<int64_t>(scale));
                push_event(s, RD_CLIENT_EVENT_MOUSE_MOVE, lx, ly, 0u, 0, 0);
            }
            return 0;

        case WM_LBUTTONDOWN: push_event(s, RD_CLIENT_EVENT_MOUSE_BUTTON, 0, 0, kMouseLeft, 1, 0); return 0;
        case WM_LBUTTONUP:   push_event(s, RD_CLIENT_EVENT_MOUSE_BUTTON, 0, 0, kMouseLeft, 0, 0); return 0;
        case WM_RBUTTONDOWN: push_event(s, RD_CLIENT_EVENT_MOUSE_BUTTON, 0, 0, kMouseRight, 1, 0); return 0;
        case WM_RBUTTONUP:   push_event(s, RD_CLIENT_EVENT_MOUSE_BUTTON, 0, 0, kMouseRight, 0, 0); return 0;
        case WM_MBUTTONDOWN: push_event(s, RD_CLIENT_EVENT_MOUSE_BUTTON, 0, 0, kMouseMiddle, 1, 0); return 0;
        case WM_MBUTTONUP:   push_event(s, RD_CLIENT_EVENT_MOUSE_BUTTON, 0, 0, kMouseMiddle, 0, 0); return 0;
        case WM_XBUTTONDOWN:
            push_event(s, RD_CLIENT_EVENT_MOUSE_BUTTON, 0, 0,
                       GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? kMouseBack : kMouseForward, 1, 0);
            return TRUE;
        case WM_XBUTTONUP:
            push_event(s, RD_CLIENT_EVENT_MOUSE_BUTTON, 0, 0,
                       GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? kMouseBack : kMouseForward, 0, 0);
            return TRUE;

        case WM_MOUSEWHEEL: {
            int32_t dy = GET_WHEEL_DELTA_WPARAM(wparam) / 4;
            push_event(s, RD_CLIENT_EVENT_MOUSE_WHEEL, 0, dy, 0, 0, 0);
            return 0;
        }
        case WM_MOUSEHWHEEL: {
            int32_t dx = GET_WHEEL_DELTA_WPARAM(wparam) / 4;
            push_event(s, RD_CLIENT_EVENT_MOUSE_WHEEL, dx, 0, 0, 0, 0);
            return 0;
        }

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            push_event(s, RD_CLIENT_EVENT_KEY_EVENT, 0, 0,
                       static_cast<uint32_t>(wparam), query_win_modifiers(), 1u);
            return 0;

        case WM_KEYUP:
        case WM_SYSKEYUP:
            push_event(s, RD_CLIENT_EVENT_KEY_EVENT, 0, 0,
                       static_cast<uint32_t>(wparam), query_win_modifiers(), 0u);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void destroy_session_resources(RdClientSession* s) {
    if (s == nullptr) return;
    if (s->custom_cursor != nullptr) {
        DestroyIcon(s->custom_cursor);
        s->custom_cursor = nullptr;
    }
    if (s->hwnd != nullptr) {
        RemoveClipboardFormatListener(s->hwnd);
        DestroyWindow(s->hwnd);
        s->hwnd = nullptr;
    }
    safe_release(s->decoder);
    safe_release(s->dxgi_manager);
    if (s->mf_started) {
        MFShutdown();
        s->mf_started = false;
    }
    release_video_processor(s);
    safe_release(s->swapchain);
    safe_release(s->video_context);
    safe_release(s->video_device);
    safe_release(s->context);
    safe_release(s->device);
    delete s;
}

} // namespace

extern "C" {

int64_t joyeer_rd_client_create(
    const uint8_t* title_utf8,
    int64_t title_len,
    uint32_t logical_width,
    uint32_t logical_height,
    uint32_t codec,
    uint32_t flags) {
    if (logical_width < 320 || logical_height < 240 ||
        (codec != RD_CLIENT_CODEC_H264 && codec != RD_CLIENT_CODEC_HEVC)) {
        return RD_CLIENT_ERR_INVALID_ARGUMENT;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    if (!g_wndclass_registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = rd_wnd_proc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWndClassName;
        if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return RD_CLIENT_ERR_PLATFORM;
        }
        g_wndclass_registered = true;
    }

    wchar_t title_w[256] = L"Joyeer Remote Desktop";
    if (title_utf8 != nullptr && title_len > 0) {
        int written = MultiByteToWideChar(
            CP_UTF8, 0, reinterpret_cast<const char*>(title_utf8),
            static_cast<int>(title_len), title_w, 255);
        if (written > 0) title_w[written] = L'\0';
    }

    auto* s = new (std::nothrow) RdClientSession();
    if (s == nullptr) return RD_CLIENT_ERR_PLATFORM;
    s->logical_width = logical_width;
    s->logical_height = logical_height;
    s->physical_width = logical_width;
    s->physical_height = logical_height;
    s->codec = codec;
    s->flags = flags;

    RECT rc = {0, 0, static_cast<LONG>(logical_width), static_cast<LONG>(logical_height)};
    DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRectEx(&rc, style, FALSE, 0);

    s->hwnd = CreateWindowExW(
        0,
        kWndClassName,
        title_w,
        style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hinst, s);
    if (s->hwnd == nullptr) {
        delete s;
        return RD_CLIENT_ERR_PLATFORM;
    }

    UINT dpi = GetDpiForWindow(s->hwnd);
    if (dpi == 0) dpi = 96;
    s->dpi_scale_milli = (dpi * 1000u + 48u) / 96u;
    RECT client_rc = {};
    GetClientRect(s->hwnd, &client_rc);
    if (client_rc.right > 0 && client_rc.bottom > 0) {
        s->physical_width = static_cast<uint32_t>(client_rc.right);
        s->physical_height = static_cast<uint32_t>(client_rc.bottom);
    }

    RAWINPUTDEVICE rid = {};
    rid.usUsagePage = 0x01; // Generic desktop
    rid.usUsage = 0x02;     // Mouse
    rid.dwFlags = 0;
    rid.hwndTarget = s->hwnd;
    RegisterRawInputDevices(&rid, 1, sizeof(rid));
    AddClipboardFormatListener(s->hwnd);

    if ((flags & RD_CLIENT_FLAG_HIDDEN_WINDOW) == 0u) {
        ShowWindow(s->hwnd, SW_SHOW);
    }

    if (!init_d3d11(s) || !init_mf_decoder(s, codec)) {
        destroy_session_resources(s);
        return RD_CLIENT_ERR_PLATFORM;
    }

    AcquireSRWLockExclusive(&g_client_table_lock);
    int64_t handle = RD_CLIENT_ERR_PLATFORM;
    for (uint32_t i = 0; i < kMaxClientSessions; ++i) {
        if (!g_client_slots[i].occupied) {
            g_client_slots[i].generation += 1u;
            if (g_client_slots[i].generation == 0u) g_client_slots[i].generation = 1u;
            g_client_slots[i].occupied = true;
            g_client_slots[i].session = s;
            handle = encode_handle(i, g_client_slots[i].generation);
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_client_table_lock);
    if (handle <= 0) {
        destroy_session_resources(s);
    }
    return handle;
}

void joyeer_rd_client_destroy(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!decode_handle(handle, &slot, &gen)) return;

    AcquireSRWLockExclusive(&g_client_table_lock);
    RdClientSession* s = nullptr;
    if (g_client_slots[slot].occupied && g_client_slots[slot].generation == gen) {
        s = g_client_slots[slot].session;
        g_client_slots[slot].occupied = false;
        g_client_slots[slot].session = nullptr;
    }
    ReleaseSRWLockExclusive(&g_client_table_lock);
    release_session(s);
}

int32_t joyeer_rd_client_wait_events(int64_t handle, int32_t timeout_ms) {
    RdClientSession* s = acquire_session(handle);
    if (s == nullptr) return RD_CLIENT_ERR_INVALID_HANDLE;
    if (timeout_ms > 0) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(timeout_ms), QS_ALLINPUT);
    }
    MSG msg = {};
    while (PeekMessageW(&msg, s->hwnd, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    release_session(s);
    return RD_CLIENT_OK;
}

int32_t joyeer_rd_client_poll_event(int64_t handle, uint8_t* out_event_32b) {
    if (out_event_32b == nullptr) return RD_CLIENT_ERR_INVALID_ARGUMENT;
    RdClientSession* s = acquire_session(handle);
    if (s == nullptr) return RD_CLIENT_ERR_INVALID_HANDLE;

    AcquireSRWLockExclusive(&s->event_lock);
    if (s->event_count == 0u) {
        ReleaseSRWLockExclusive(&s->event_lock);
        release_session(s);
        return 0;
    }
    memcpy(out_event_32b, s->events[s->event_head].bytes, RD_CLIENT_EVENT_BYTES);
    s->event_head = (s->event_head + 1u) % kEventQueueCap;
    s->event_count -= 1u;
    ReleaseSRWLockExclusive(&s->event_lock);
    release_session(s);
    return 1;
}

int32_t joyeer_rd_client_decode_and_present(
    int64_t handle,
    uint32_t codec,
    bool is_keyframe,
    const uint8_t* annexb_bytes,
    int64_t annexb_len,
    uint64_t capture_ts_ns) {
    if (annexb_bytes == nullptr || annexb_len <= 0) return RD_CLIENT_ERR_INVALID_ARGUMENT;
    RdClientSession* s = acquire_session(handle);
    if (s == nullptr) return RD_CLIENT_ERR_INVALID_HANDLE;

    if (codec != s->codec || !s->decoder_configured) {
        if (!init_mf_decoder(s, codec)) {
            release_session(s);
            return RD_CLIENT_ERR_PLATFORM;
        }
    }

    IMFMediaBuffer* in_buf = nullptr;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(annexb_len), &in_buf))) {
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }
    BYTE* dst = nullptr;
    if (SUCCEEDED(in_buf->Lock(&dst, nullptr, nullptr))) {
        memcpy(dst, annexb_bytes, static_cast<size_t>(annexb_len));
        in_buf->Unlock();
        in_buf->SetCurrentLength(static_cast<DWORD>(annexb_len));
    }

    IMFSample* in_sample = nullptr;
    if (FAILED(MFCreateSample(&in_sample))) {
        in_buf->Release();
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }
    in_sample->AddBuffer(in_buf);
    in_buf->Release();
    in_sample->SetSampleTime(static_cast<LONGLONG>(capture_ts_ns / 100ULL));
    if (is_keyframe) {
        in_sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    }

    bool input_submitted = false;
    HRESULT input_hr = s->decoder->ProcessInput(0, in_sample, 0);
    if (SUCCEEDED(input_hr)) {
        input_submitted = true;
    } else if (input_hr != MF_E_NOTACCEPTING) {
        in_sample->Release();
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }

    // Drain decoded output frames, retrying ProcessInput if the MFT initially returned MF_E_NOTACCEPTING.
    for (int attempt = 0; attempt < 8; ++attempt) {
        MFT_OUTPUT_STREAM_INFO stream_info = {};
        s->decoder->GetOutputStreamInfo(0, &stream_info);

        MFT_OUTPUT_DATA_BUFFER out_data = {};
        IMFSample* out_sample = nullptr;
        bool mft_provides_samples =
            (stream_info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
        if (!mft_provides_samples) {
            if (SUCCEEDED(MFCreateSample(&out_sample))) {
                IMFMediaBuffer* out_buf = nullptr;
                DWORD bytes = stream_info.cbSize > 0 ? stream_info.cbSize : (s->physical_width * s->physical_height * 3 / 2);
                if (SUCCEEDED(MFCreateMemoryBuffer(bytes, &out_buf))) {
                    out_sample->AddBuffer(out_buf);
                    out_buf->Release();
                }
            }
            out_data.pSample = out_sample;
        }

        DWORD status = 0;
        HRESULT hr = s->decoder->ProcessOutput(0, 1, &out_data, &status);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            safe_release(out_data.pSample);
            safe_release(out_data.pEvents);
            configure_decoder_output_type(s);
            continue;
        }
        if (SUCCEEDED(hr) && out_data.pSample != nullptr) {
            present_decoded_sample(s, out_data.pSample);
            out_data.pSample->Release();
            safe_release(out_data.pEvents);
            if (!input_submitted) {
                if (SUCCEEDED(s->decoder->ProcessInput(0, in_sample, 0))) {
                    input_submitted = true;
                    continue;
                }
            }
            break;
        }
        safe_release(out_data.pSample);
        safe_release(out_data.pEvents);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT && !input_submitted) {
            if (SUCCEEDED(s->decoder->ProcessInput(0, in_sample, 0))) {
                input_submitted = true;
                continue;
            }
        }
        break;
    }

    in_sample->Release();
    release_session(s);
    return RD_CLIENT_OK;
}

int32_t joyeer_rd_client_set_cursor_shape(
    int64_t handle,
    uint32_t width,
    uint32_t height,
    uint32_t hotspot_x,
    uint32_t hotspot_y,
    bool visible,
    const uint8_t* rgba,
    int64_t rgba_len) {
    RdClientSession* s = acquire_session(handle);
    if (s == nullptr) return RD_CLIENT_ERR_INVALID_HANDLE;

    if (!visible || width == 0 || height == 0) {
        AcquireSRWLockExclusive(&s->render_lock);
        s->cursor_visible = visible;
        if (s->custom_cursor != nullptr) {
            DestroyIcon(s->custom_cursor);
            s->custom_cursor = nullptr;
        }
        ReleaseSRWLockExclusive(&s->render_lock);
        PostMessageW(s->hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(s->hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
        release_session(s);
        return RD_CLIENT_OK;
    }
    if (rgba == nullptr || rgba_len < static_cast<int64_t>(width) * static_cast<int64_t>(height) * 4) {
        release_session(s);
        return RD_CLIENT_ERR_INVALID_ARGUMENT;
    }

    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = static_cast<LONG>(width);
    bi.bV5Height = -static_cast<LONG>(height); // Top-down DIB
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC hdc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP color_bmp = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (color_bmp == nullptr || bits == nullptr) {
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }

    // Convert RGBA8 -> BGRA8 for Win32 DIB.
    uint8_t* dst = static_cast<uint8_t*>(bits);
    size_t pixel_count = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t i = 0; i < pixel_count; ++i) {
        dst[i * 4 + 0] = rgba[i * 4 + 2];
        dst[i * 4 + 1] = rgba[i * 4 + 1];
        dst[i * 4 + 2] = rgba[i * 4 + 0];
        dst[i * 4 + 3] = rgba[i * 4 + 3];
    }

    // Zero-initialized 1bpp monochrome AND mask (word-aligned stride per Win32 CreateBitmap).
    size_t mask_stride = ((static_cast<size_t>(width) + 15u) / 16u) * 2u;
    uint8_t* mask_bits = static_cast<uint8_t*>(calloc(mask_stride * static_cast<size_t>(height), 1));
    HBITMAP mask_bmp = mask_bits != nullptr
        ? CreateBitmap(static_cast<int>(width), static_cast<int>(height), 1, 1, mask_bits)
        : nullptr;
    free(mask_bits);
    if (mask_bmp == nullptr) {
        DeleteObject(color_bmp);
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }

    ICONINFO ii = {};
    ii.fIcon = FALSE; // Cursor, not icon
    ii.xHotspot = hotspot_x;
    ii.yHotspot = hotspot_y;
    ii.hbmMask = mask_bmp;
    ii.hbmColor = color_bmp;

    HCURSOR new_cursor = reinterpret_cast<HCURSOR>(CreateIconIndirect(&ii));
    DeleteObject(color_bmp);
    DeleteObject(mask_bmp);
    if (new_cursor == nullptr) {
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }

    AcquireSRWLockExclusive(&s->render_lock);
    s->cursor_visible = true;
    if (s->custom_cursor != nullptr) DestroyIcon(s->custom_cursor);
    s->custom_cursor = new_cursor;
    ReleaseSRWLockExclusive(&s->render_lock);
    PostMessageW(s->hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(s->hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
    release_session(s);
    return RD_CLIENT_OK;
}

int32_t joyeer_rd_client_get_clipboard_utf8(
    int64_t handle,
    uint8_t* out_utf8,
    int32_t out_cap) {
    if (out_utf8 == nullptr || out_cap <= 0) return RD_CLIENT_ERR_INVALID_ARGUMENT;
    RdClientSession* s = acquire_session(handle);
    if (s == nullptr) return RD_CLIENT_ERR_INVALID_HANDLE;

    int32_t result = 0;
    if (OpenClipboard(s->hwnd)) {
        HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
        if (hdata != nullptr) {
            const wchar_t* wstr = static_cast<const wchar_t*>(GlobalLock(hdata));
            if (wstr != nullptr) {
                size_t wlen = wcslen(wstr);
                if (wlen > 0) {
                    int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, static_cast<int>(wlen),
                                                     nullptr, 0, nullptr, nullptr);
                    if (needed > out_cap) {
                        result = RD_CLIENT_ERR_BUFFER_TOO_SMALL;
                    } else if (needed > 0) {
                        int written = WideCharToMultiByte(CP_UTF8, 0, wstr, static_cast<int>(wlen),
                                                          reinterpret_cast<char*>(out_utf8), needed,
                                                          nullptr, nullptr);
                        if (written > 0) result = written;
                    }
                }
                GlobalUnlock(hdata);
            }
        }
        CloseClipboard();
    }
    release_session(s);
    return result;
}

int32_t joyeer_rd_client_set_clipboard_utf8(
    int64_t handle,
    const uint8_t* utf8,
    int64_t utf8_len) {
    if (utf8_len < 0 || (utf8_len > 0 && utf8 == nullptr)) return RD_CLIENT_ERR_INVALID_ARGUMENT;
    RdClientSession* s = acquire_session(handle);
    if (s == nullptr) return RD_CLIENT_ERR_INVALID_HANDLE;

    int wlen = (utf8_len == 0)
        ? 0
        : MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(utf8),
                              static_cast<int>(utf8_len), nullptr, 0);
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(wlen + 1) * sizeof(wchar_t));
    if (hmem == nullptr) {
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }
    wchar_t* dst = static_cast<wchar_t*>(GlobalLock(hmem));
    if (wlen > 0) {
        MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(utf8),
                            static_cast<int>(utf8_len), dst, wlen);
    }
    dst[wlen] = L'\0';
    GlobalUnlock(hmem);

    if (!OpenClipboard(s->hwnd)) {
        GlobalFree(hmem);
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }
    EmptyClipboard();
    if (SetClipboardData(CF_UNICODETEXT, hmem) == nullptr) {
        CloseClipboard();
        GlobalFree(hmem);
        release_session(s);
        return RD_CLIENT_ERR_PLATFORM;
    }
    CloseClipboard();
    release_session(s);
    return RD_CLIENT_OK;
}

} // extern "C"

#endif // _WIN32
