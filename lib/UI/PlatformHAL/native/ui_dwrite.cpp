#ifdef _WIN32

#include "ui_native.h"

#include <dwrite.h>
#include <dwrite_2.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "dwrite.lib")

namespace {

constexpr uint32_t kMaxTextEngines = 32;

void write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void write_i32_le(uint8_t* dst, int32_t v) {
    write_u32_le(dst, static_cast<uint32_t>(v));
}

void write_f32_le(uint8_t* dst, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    write_u32_le(dst, bits);
}

bool decode_utf8_to_utf16(
    const uint8_t* bytes,
    int64_t len,
    std::wstring& out_utf16,
    std::vector<uint32_t>& out_utf8_offsets) {
    out_utf16.clear();
    out_utf8_offsets.clear();
    if (len == 0) return true;
    if (!bytes || len < 0) return false;

    int64_t i = 0;
    while (i < len) {
        uint32_t start = static_cast<uint32_t>(i);
        uint8_t b0 = bytes[i];
        uint32_t cp = 0xFFFDu;
        if (b0 < 0x80u) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < len && (bytes[i + 1] & 0xC0u) == 0x80u) {
            cp = ((b0 & 0x1Fu) << 6) | (bytes[i + 1] & 0x3Fu);
            if (cp < 0x80u) cp = 0xFFFDu;
            i += 2;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < len &&
                   (bytes[i + 1] & 0xC0u) == 0x80u && (bytes[i + 2] & 0xC0u) == 0x80u) {
            cp = ((b0 & 0x0Fu) << 12) | ((bytes[i + 1] & 0x3Fu) << 6) | (bytes[i + 2] & 0x3Fu);
            if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
            i += 3;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < len &&
                   (bytes[i + 1] & 0xC0u) == 0x80u && (bytes[i + 2] & 0xC0u) == 0x80u &&
                   (bytes[i + 3] & 0xC0u) == 0x80u) {
            cp = ((b0 & 0x07u) << 18) | ((bytes[i + 1] & 0x3Fu) << 12) |
                 ((bytes[i + 2] & 0x3Fu) << 6) | (bytes[i + 3] & 0x3Fu);
            if (cp < 0x10000u || cp > 0x10FFFFu) cp = 0xFFFDu;
            i += 4;
        } else {
            i += 1;
        }

        if (cp <= 0xFFFFu) {
            out_utf16.push_back(static_cast<wchar_t>(cp));
            out_utf8_offsets.push_back(start);
        } else {
            uint32_t adj = cp - 0x10000u;
            out_utf16.push_back(static_cast<wchar_t>(0xD800u + (adj >> 10)));
            out_utf8_offsets.push_back(start);
            out_utf16.push_back(static_cast<wchar_t>(0xDC00u + (adj & 0x3FFu)));
            out_utf8_offsets.push_back(start);
        }
    }
    return true;
}

std::wstring utf8_to_wstring(const uint8_t* bytes, int64_t len) {
    std::wstring w;
    std::vector<uint32_t> offsets;
    decode_utf8_to_utf16(bytes, len, w, offsets);
    return w;
}

DWRITE_FONT_WEIGHT clamp_weight(uint32_t weight) {
    if (weight < 100u) return DWRITE_FONT_WEIGHT_THIN;
    if (weight > 950u) return DWRITE_FONT_WEIGHT_ULTRA_BLACK;
    return static_cast<DWRITE_FONT_WEIGHT>(weight);
}

DWRITE_FONT_STYLE map_style(uint32_t style) {
    return style == JOYEER_UI_FONT_STYLE_ITALIC ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
}

struct ScriptRun {
    uint32_t start;
    uint32_t length;
    DWRITE_SCRIPT_ANALYSIS analysis;
};

class SimpleTextAnalysisSource final : public IDWriteTextAnalysisSource {
public:
    SimpleTextAnalysisSource(const wchar_t* text, uint32_t length, const wchar_t* locale)
        : text_(text), length_(length), locale_(locale ? locale : L"en-US") {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextAnalysisSource)) {
            *ppv = static_cast<IDWriteTextAnalysisSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE GetTextAtPosition(
        UINT32 textPosition, const WCHAR** textString, UINT32* textLength) override {
        if (textPosition >= length_) {
            *textString = nullptr;
            *textLength = 0;
            return S_OK;
        }
        *textString = text_ + textPosition;
        *textLength = length_ - textPosition;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetTextBeforePosition(
        UINT32 textPosition, const WCHAR** textString, UINT32* textLength) override {
        if (textPosition == 0 || textPosition > length_) {
            *textString = nullptr;
            *textLength = 0;
            return S_OK;
        }
        *textString = text_;
        *textLength = textPosition;
        return S_OK;
    }

    DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override {
        return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    }

    HRESULT STDMETHODCALLTYPE GetLocaleName(
        UINT32 textPosition, UINT32* textLength, const WCHAR** localeName) override {
        *textLength = (textPosition < length_) ? (length_ - textPosition) : 0;
        *localeName = locale_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetNumberSubstitution(
        UINT32 textPosition, UINT32* textLength, IDWriteNumberSubstitution** numberSubstitution) override {
        *textLength = (textPosition < length_) ? (length_ - textPosition) : 0;
        *numberSubstitution = nullptr;
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    const wchar_t* text_;
    uint32_t length_;
    const wchar_t* locale_;
};

class SimpleTextAnalysisSink final : public IDWriteTextAnalysisSink {
public:
    std::vector<ScriptRun> script_runs;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextAnalysisSink)) {
            *ppv = static_cast<IDWriteTextAnalysisSink*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE SetScriptAnalysis(
        UINT32 textPosition, UINT32 textLength, const DWRITE_SCRIPT_ANALYSIS* scriptAnalysis) override {
        if (scriptAnalysis && textLength > 0) {
            script_runs.push_back(ScriptRun{textPosition, textLength, *scriptAnalysis});
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetLineBreakpoints(
        UINT32, UINT32, const DWRITE_LINE_BREAKPOINT*) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetBidiLevel(UINT32, UINT32, UINT8, UINT8) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetNumberSubstitution(UINT32, UINT32, IDWriteNumberSubstitution*) override {
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
};

struct ResolvedFont {
    std::wstring family;
    DWRITE_FONT_WEIGHT weight;
    DWRITE_FONT_STYLE style;
    uint32_t primary_face_id;
};

struct JoyeerTextEngine {
    IDWriteFactory* factory = nullptr;
    IDWriteFactory2* factory2 = nullptr;
    IDWriteFontCollection* system_fonts = nullptr;
    IDWriteFontFallback* system_fallback = nullptr;
    IDWriteTextAnalyzer* analyzer = nullptr;

    std::vector<ResolvedFont> resolved_fonts;
    std::vector<IDWriteFontFace*> faces;
    std::unordered_map<std::string, uint32_t> face_key_to_id;

    ~JoyeerTextEngine() {
        for (IDWriteFontFace* face : faces) {
            if (face) face->Release();
        }
        if (analyzer) analyzer->Release();
        if (system_fallback) system_fallback->Release();
        if (system_fonts) system_fonts->Release();
        if (factory2) factory2->Release();
        if (factory) factory->Release();
    }

    uint32_t register_face(IDWriteFontFace* face) {
        if (!face) return 0;

        std::string key;
        UINT32 file_count = 0;
        if (SUCCEEDED(face->GetFiles(&file_count, nullptr)) && file_count > 0) {
            std::vector<IDWriteFontFile*> files(file_count, nullptr);
            if (SUCCEEDED(face->GetFiles(&file_count, files.data())) && files[0]) {
                const void* ref_key = nullptr;
                UINT32 ref_key_size = 0;
                if (SUCCEEDED(files[0]->GetReferenceKey(&ref_key, &ref_key_size)) && ref_key && ref_key_size > 0) {
                    key.assign(static_cast<const char*>(ref_key), ref_key_size);
                }
            }
            for (IDWriteFontFile* f : files) {
                if (f) f->Release();
            }
        }
        uint32_t face_index = face->GetIndex();
        uint32_t sims = static_cast<uint32_t>(face->GetSimulations());
        uint32_t face_type = static_cast<uint32_t>(face->GetType());
        if (key.empty()) {
            uintptr_t ptr_val = reinterpret_cast<uintptr_t>(face);
            key.append(reinterpret_cast<const char*>(&ptr_val), sizeof(ptr_val));
        }
        key.append(reinterpret_cast<const char*>(&face_index), sizeof(face_index));
        key.append(reinterpret_cast<const char*>(&sims), sizeof(sims));
        key.append(reinterpret_cast<const char*>(&face_type), sizeof(face_type));

        auto it = face_key_to_id.find(key);
        if (it != face_key_to_id.end()) {
            return it->second;
        }
        face->AddRef();
        faces.push_back(face);
        uint32_t id = static_cast<uint32_t>(faces.size()); // 1-based
        face_key_to_id.emplace(std::move(key), id);
        return id;
    }

    IDWriteFontFace* lookup_face(uint32_t face_id) const {
        if (face_id == 0 || face_id > faces.size()) return nullptr;
        return faces[face_id - 1];
    }

    IDWriteFontFace* find_matching_face(
        const std::wstring& family_name,
        DWRITE_FONT_WEIGHT weight,
        DWRITE_FONT_STYLE style,
        std::wstring& out_resolved_family) {
        if (!system_fonts) return nullptr;

        auto try_family = [&](const wchar_t* name) -> IDWriteFontFace* {
            if (!name || name[0] == L'\0') return nullptr;
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (FAILED(system_fonts->FindFamilyName(name, &index, &exists)) || !exists) {
                return nullptr;
            }
            IDWriteFontFamily* fam = nullptr;
            if (FAILED(system_fonts->GetFontFamily(index, &fam)) || !fam) {
                return nullptr;
            }
            IDWriteFont* font = nullptr;
            HRESULT hr = fam->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, style, &font);
            fam->Release();
            if (FAILED(hr) || !font) return nullptr;
            IDWriteFontFace* face = nullptr;
            hr = font->CreateFontFace(&face);
            font->Release();
            if (FAILED(hr) || !face) return nullptr;
            out_resolved_family = name;
            return face;
        };

        if (!family_name.empty()) {
            if (IDWriteFontFace* face = try_family(family_name.c_str())) {
                return face;
            }
        }
        static const wchar_t* const kDefaultFamilies[] = {
            L"Segoe UI",
            L"Arial",
            L"Tahoma",
            L"Consolas",
        };
        for (const wchar_t* candidate : kDefaultFamilies) {
            if (IDWriteFontFace* face = try_family(candidate)) {
                return face;
            }
        }
        // Last resort: first font family in the system collection.
        UINT32 count = system_fonts->GetFontFamilyCount();
        for (UINT32 i = 0; i < count; ++i) {
            IDWriteFontFamily* fam = nullptr;
            if (FAILED(system_fonts->GetFontFamily(i, &fam)) || !fam) continue;
            IDWriteFont* font = nullptr;
            HRESULT hr = fam->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, style, &font);
            if (SUCCEEDED(hr) && font) {
                IDWriteFontFace* face = nullptr;
                if (SUCCEEDED(font->CreateFontFace(&face)) && face) {
                    IDWriteLocalizedStrings* names = nullptr;
                    if (SUCCEEDED(fam->GetFamilyNames(&names)) && names) {
                        UINT32 name_len = 0;
                        if (SUCCEEDED(names->GetStringLength(0, &name_len)) && name_len > 0) {
                            out_resolved_family.resize(name_len);
                            names->GetString(0, out_resolved_family.data(), name_len + 1);
                        }
                        names->Release();
                    }
                    font->Release();
                    fam->Release();
                    return face;
                }
                font->Release();
            }
            fam->Release();
        }
        return nullptr;
    }
};

struct TextEngineSlot {
    uint32_t generation = 0;
    bool occupied = false;
    JoyeerTextEngine* engine = nullptr;
};

SRWLOCK g_text_lock = SRWLOCK_INIT;
TextEngineSlot g_text_slots[kMaxTextEngines];

int64_t encode_handle(uint32_t slot, uint32_t generation) {
    return (static_cast<int64_t>(generation) << 16) | static_cast<int64_t>(slot + 1u);
}

bool decode_handle(int64_t handle, uint32_t* out_slot, uint32_t* out_generation) {
    if (handle <= 0) return false;
    uint32_t slot_plus_one = static_cast<uint32_t>(handle & 0xFFFF);
    uint32_t gen = static_cast<uint32_t>((static_cast<uint64_t>(handle) >> 16) & 0xFFFFFFFFu);
    if (slot_plus_one == 0 || slot_plus_one > kMaxTextEngines || gen == 0) return false;
    *out_slot = slot_plus_one - 1u;
    *out_generation = gen;
    return true;
}

JoyeerTextEngine* lookup_engine_locked(int64_t handle) {
    uint32_t slot = 0;
    uint32_t gen = 0;
    if (!decode_handle(handle, &slot, &gen)) return nullptr;
    if (!g_text_slots[slot].occupied || g_text_slots[slot].generation != gen) return nullptr;
    return g_text_slots[slot].engine;
}

struct ShapedGlyphRecord {
    uint32_t font_face_id;
    uint32_t glyph_id;
    float x;
    float y;
    float advance;
    uint32_t utf8_offset;
};

void accumulate_face_metrics(
    IDWriteFontFace* face,
    float font_size_px,
    float& max_ascent,
    float& max_descent,
    float& max_line_gap) {
    if (!face) return;
    DWRITE_FONT_METRICS fm{};
    face->GetMetrics(&fm);
    if (fm.designUnitsPerEm == 0) return;
    float scale = font_size_px / static_cast<float>(fm.designUnitsPerEm);
    float ascent = static_cast<float>(fm.ascent) * scale;
    float descent = static_cast<float>(fm.descent) * scale;
    float line_gap = static_cast<float>(fm.lineGap) * scale;
    if (ascent > max_ascent) max_ascent = ascent;
    if (descent > max_descent) max_descent = descent;
    if (line_gap > max_line_gap) max_line_gap = line_gap;
}

bool shape_subrun(
    JoyeerTextEngine* eng,
    IDWriteFontFace* face,
    uint32_t face_id,
    const wchar_t* text,
    uint32_t run_start,
    uint32_t run_len,
    const DWRITE_SCRIPT_ANALYSIS& script_analysis,
    float font_size_px,
    float scale_factor,
    const std::vector<uint32_t>& utf8_offsets,
    float& pen_x,
    std::vector<ShapedGlyphRecord>& out_records) {
    if (run_len == 0 || !face) return true;

    const float effective_size = font_size_px * scale_factor;
    std::vector<uint16_t> cluster_map(run_len);
    std::vector<DWRITE_SHAPING_TEXT_PROPERTIES> text_props(run_len);

    uint32_t max_glyphs = std::max<uint32_t>(run_len * 3u / 2u + 16u, 32u);
    std::vector<uint16_t> glyph_indices;
    std::vector<DWRITE_SHAPING_GLYPH_PROPERTIES> glyph_props;
    uint32_t actual_glyphs = 0;

    for (int attempt = 0; attempt < 4; ++attempt) {
        glyph_indices.resize(max_glyphs);
        glyph_props.resize(max_glyphs);
        HRESULT hr = eng->analyzer->GetGlyphs(
            text + run_start,
            run_len,
            face,
            FALSE,
            FALSE,
            &script_analysis,
            L"en-US",
            nullptr,
            nullptr,
            nullptr,
            0,
            max_glyphs,
            cluster_map.data(),
            text_props.data(),
            glyph_indices.data(),
            glyph_props.data(),
            &actual_glyphs);
        if (hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) {
            max_glyphs = std::max<uint32_t>(max_glyphs * 2u, actual_glyphs + 16u);
            continue;
        }
        if (FAILED(hr)) return false;
        break;
    }

    if (actual_glyphs == 0) return true;

    std::vector<float> advances(actual_glyphs, 0.0f);
    std::vector<DWRITE_GLYPH_OFFSET> offsets(actual_glyphs);
    HRESULT hr = eng->analyzer->GetGlyphPlacements(
        text + run_start,
        cluster_map.data(),
        text_props.data(),
        run_len,
        glyph_indices.data(),
        glyph_props.data(),
        actual_glyphs,
        face,
        effective_size,
        FALSE,
        FALSE,
        &script_analysis,
        L"en-US",
        nullptr,
        nullptr,
        0,
        advances.data(),
        offsets.data());
    if (FAILED(hr)) return false;

    // Build reverse map: glyph index -> earliest UTF-16 code unit in this run.
    std::vector<uint32_t> glyph_to_utf16(actual_glyphs, run_start);
    std::vector<bool> glyph_mapped(actual_glyphs, false);
    for (uint32_t i = 0; i < run_len; ++i) {
        uint16_t gi = cluster_map[i];
        if (gi < actual_glyphs && !glyph_mapped[gi]) {
            glyph_mapped[gi] = true;
            glyph_to_utf16[gi] = run_start + i;
        }
    }
    uint32_t last_u16 = run_start;
    for (uint32_t g = 0; g < actual_glyphs; ++g) {
        if (glyph_mapped[g]) {
            last_u16 = glyph_to_utf16[g];
        } else {
            glyph_to_utf16[g] = last_u16;
        }
    }

    for (uint32_t g = 0; g < actual_glyphs; ++g) {
        uint32_t u16_pos = glyph_to_utf16[g];
        uint32_t u8_off = (u16_pos < utf8_offsets.size()) ? utf8_offsets[u16_pos] : 0u;
        ShapedGlyphRecord rec{};
        rec.font_face_id = face_id;
        rec.glyph_id = glyph_indices[g];
        rec.x = pen_x + offsets[g].advanceOffset;
        rec.y = -offsets[g].ascenderOffset;
        rec.advance = advances[g];
        rec.utf8_offset = u8_off;
        out_records.push_back(rec);
        pen_x += advances[g];
    }
    return true;
}

} // namespace

extern "C" {

int64_t joyeer_ui_text_create(void) {
    auto* eng = new (std::nothrow) JoyeerTextEngine();
    if (!eng) return 0;

    HRESULT hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&eng->factory));
    if (FAILED(hr) || !eng->factory) {
        delete eng;
        return 0;
    }

    // Query IDWriteFactory2 for system font fallback (Windows 8.1+).
    eng->factory->QueryInterface(__uuidof(IDWriteFactory2), reinterpret_cast<void**>(&eng->factory2));
    if (eng->factory2) {
        eng->factory2->GetSystemFontFallback(&eng->system_fallback);
    }

    hr = eng->factory->GetSystemFontCollection(&eng->system_fonts, FALSE);
    if (FAILED(hr) || !eng->system_fonts) {
        delete eng;
        return 0;
    }

    hr = eng->factory->CreateTextAnalyzer(&eng->analyzer);
    if (FAILED(hr) || !eng->analyzer) {
        delete eng;
        return 0;
    }

    AcquireSRWLockExclusive(&g_text_lock);
    int64_t handle = 0;
    for (uint32_t i = 0; i < kMaxTextEngines; ++i) {
        if (!g_text_slots[i].occupied) {
            uint32_t gen = g_text_slots[i].generation + 1u;
            if (gen == 0) gen = 1u;
            g_text_slots[i].generation = gen;
            g_text_slots[i].occupied = true;
            g_text_slots[i].engine = eng;
            handle = encode_handle(i, gen);
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_text_lock);

    if (handle == 0) {
        delete eng;
        return 0;
    }
    return handle;
}

void joyeer_ui_text_destroy(int64_t engine) {
    uint32_t slot = 0;
    uint32_t gen = 0;
    if (!decode_handle(engine, &slot, &gen)) return;

    JoyeerTextEngine* victim = nullptr;
    AcquireSRWLockExclusive(&g_text_lock);
    if (g_text_slots[slot].occupied && g_text_slots[slot].generation == gen) {
        victim = g_text_slots[slot].engine;
        g_text_slots[slot].occupied = false;
        g_text_slots[slot].engine = nullptr;
    }
    ReleaseSRWLockExclusive(&g_text_lock);

    delete victim;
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

    AcquireSRWLockExclusive(&g_text_lock);
    JoyeerTextEngine* eng = lookup_engine_locked(engine);
    if (!eng) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }

    std::wstring req_family = (family_len > 0) ? utf8_to_wstring(family_utf8, family_len) : std::wstring();
    DWRITE_FONT_WEIGHT dwrite_weight = clamp_weight(weight);
    DWRITE_FONT_STYLE dwrite_style = map_style(style);

    std::wstring resolved_family;
    IDWriteFontFace* face = eng->find_matching_face(req_family, dwrite_weight, dwrite_style, resolved_family);
    if (!face) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }
    uint32_t face_id = eng->register_face(face);
    face->Release();
    if (face_id == 0) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    // Reuse existing resolved font entry if identical.
    for (size_t i = 0; i < eng->resolved_fonts.size(); ++i) {
        const ResolvedFont& rf = eng->resolved_fonts[i];
        if (rf.primary_face_id == face_id && rf.weight == dwrite_weight &&
            rf.style == dwrite_style && rf.family == resolved_family) {
            ReleaseSRWLockExclusive(&g_text_lock);
            return static_cast<int32_t>(i + 1);
        }
    }

    eng->resolved_fonts.push_back(ResolvedFont{
        std::move(resolved_family),
        dwrite_weight,
        dwrite_style,
        face_id,
    });
    int32_t font_id = static_cast<int32_t>(eng->resolved_fonts.size());
    ReleaseSRWLockExclusive(&g_text_lock);
    return font_id;
}

int32_t joyeer_ui_text_shape_line(
    int64_t engine,
    int32_t font_id, float font_size_px, float dpi_scale,
    const uint8_t* text_utf8, int64_t text_len,
    uint8_t* out_metrics_16b,
    uint8_t* out_glyphs, int32_t max_glyphs) {
    if (!out_metrics_16b || font_id <= 0 || font_size_px <= 0.0f || dpi_scale <= 0.0f ||
        !std::isfinite(font_size_px) || !std::isfinite(dpi_scale) ||
        text_len < 0 || (text_len > 0 && !text_utf8) || max_glyphs < 0 ||
        (max_glyphs > 0 && !out_glyphs)) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    AcquireSRWLockExclusive(&g_text_lock);
    JoyeerTextEngine* eng = lookup_engine_locked(engine);
    if (!eng) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (static_cast<size_t>(font_id) > eng->resolved_fonts.size()) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    const ResolvedFont rf = eng->resolved_fonts[static_cast<size_t>(font_id - 1)];
    IDWriteFontFace* primary_face = eng->lookup_face(rf.primary_face_id);
    if (!primary_face) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    float max_ascent = 0.0f;
    float max_descent = 0.0f;
    float max_line_gap = 0.0f;
    accumulate_face_metrics(primary_face, font_size_px, max_ascent, max_descent, max_line_gap);

    if (text_len == 0) {
        write_f32_le(out_metrics_16b + 0, 0.0f);
        write_f32_le(out_metrics_16b + 4, max_ascent);
        write_f32_le(out_metrics_16b + 8, max_descent);
        write_f32_le(out_metrics_16b + 12, max_line_gap);
        ReleaseSRWLockExclusive(&g_text_lock);
        return 0;
    }

    std::wstring utf16;
    std::vector<uint32_t> utf8_offsets;
    if (!decode_utf8_to_utf16(text_utf8, text_len, utf16, utf8_offsets)) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    const uint32_t u16_len = static_cast<uint32_t>(utf16.size());
    auto* source = new (std::nothrow) SimpleTextAnalysisSource(utf16.c_str(), u16_len, L"en-US");
    auto* sink = new (std::nothrow) SimpleTextAnalysisSink();
    if (!source || !sink) {
        if (source) source->Release();
        if (sink) sink->Release();
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    HRESULT hr = eng->analyzer->AnalyzeScript(source, 0, u16_len, sink);
    if (FAILED(hr)) {
        source->Release();
        sink->Release();
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    if (sink->script_runs.empty()) {
        DWRITE_SCRIPT_ANALYSIS def_sa{};
        sink->script_runs.push_back(ScriptRun{0, u16_len, def_sa});
    }

    std::vector<ShapedGlyphRecord> shaped;
    shaped.reserve(u16_len);
    float pen_x = 0.0f;

    for (const ScriptRun& run : sink->script_runs) {
        uint32_t pos = run.start;
        uint32_t end = run.start + run.length;
        while (pos < end) {
            uint32_t remaining = end - pos;
            uint32_t mapped_len = remaining;
            IDWriteFont* mapped_font = nullptr;
            float scale = 1.0f;

            if (eng->system_fallback) {
                HRESULT mhr = eng->system_fallback->MapCharacters(
                    source,
                    pos,
                    remaining,
                    eng->system_fonts,
                    rf.family.empty() ? nullptr : rf.family.c_str(),
                    rf.weight,
                    rf.style,
                    DWRITE_FONT_STRETCH_NORMAL,
                    &mapped_len,
                    &mapped_font,
                    &scale);
                if (FAILED(mhr) || mapped_len == 0) {
                    mapped_len = remaining;
                    if (mapped_font) {
                        mapped_font->Release();
                        mapped_font = nullptr;
                    }
                    scale = 1.0f;
                }
            }

            IDWriteFontFace* run_face = primary_face;
            uint32_t run_face_id = rf.primary_face_id;
            IDWriteFontFace* owned_face = nullptr;
            if (mapped_font) {
                if (SUCCEEDED(mapped_font->CreateFontFace(&owned_face)) && owned_face) {
                    uint32_t fid = eng->register_face(owned_face);
                    if (fid != 0) {
                        run_face = owned_face;
                        run_face_id = fid;
                        accumulate_face_metrics(
                            run_face, font_size_px * scale, max_ascent, max_descent, max_line_gap);
                    }
                }
                mapped_font->Release();
            }

            bool ok = shape_subrun(
                eng,
                run_face,
                run_face_id,
                utf16.c_str(),
                pos,
                mapped_len,
                run.analysis,
                font_size_px,
                scale,
                utf8_offsets,
                pen_x,
                shaped);
            if (owned_face) owned_face->Release();
            if (!ok) {
                source->Release();
                sink->Release();
                ReleaseSRWLockExclusive(&g_text_lock);
                return JOYEER_UI_ERR_PLATFORM;
            }
            pos += mapped_len;
        }
    }

    source->Release();
    sink->Release();

    write_f32_le(out_metrics_16b + 0, pen_x);
    write_f32_le(out_metrics_16b + 4, max_ascent);
    write_f32_le(out_metrics_16b + 8, max_descent);
    write_f32_le(out_metrics_16b + 12, max_line_gap);

    int32_t total = static_cast<int32_t>(shaped.size());
    if (total <= max_glyphs && out_glyphs) {
        for (int32_t i = 0; i < total; ++i) {
            uint8_t* dst = out_glyphs + static_cast<size_t>(i) * JOYEER_UI_SHAPED_GLYPH_BYTES;
            write_u32_le(dst + 0, shaped[static_cast<size_t>(i)].font_face_id);
            write_u32_le(dst + 4, shaped[static_cast<size_t>(i)].glyph_id);
            write_f32_le(dst + 8, shaped[static_cast<size_t>(i)].x);
            write_f32_le(dst + 12, shaped[static_cast<size_t>(i)].y);
            write_f32_le(dst + 16, shaped[static_cast<size_t>(i)].advance);
            write_u32_le(dst + 20, shaped[static_cast<size_t>(i)].utf8_offset);
        }
    }

    ReleaseSRWLockExclusive(&g_text_lock);
    return total;
}

int32_t joyeer_ui_text_rasterize_glyph(
    int64_t engine,
    uint32_t font_face_id, uint32_t glyph_id,
    float font_size_px, float dpi_scale,
    uint8_t* out_info_16b,
    uint8_t* out_pixels, int32_t out_pixels_cap) {
    if (!out_info_16b || font_face_id == 0 || glyph_id > 0xFFFFu ||
        font_size_px <= 0.0f || dpi_scale <= 0.0f ||
        !std::isfinite(font_size_px) || !std::isfinite(dpi_scale) ||
        out_pixels_cap < 0) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    AcquireSRWLockExclusive(&g_text_lock);
    JoyeerTextEngine* eng = lookup_engine_locked(engine);
    if (!eng) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    IDWriteFontFace* face = eng->lookup_face(font_face_id);
    if (!face) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    UINT16 gid16 = static_cast<UINT16>(glyph_id);
    FLOAT zero_advance = 0.0f;
    DWRITE_GLYPH_OFFSET zero_offset{0.0f, 0.0f};
    DWRITE_GLYPH_RUN run{};
    run.fontFace = face;
    run.fontEmSize = font_size_px * dpi_scale;
    run.glyphCount = 1;
    run.glyphIndices = &gid16;
    run.glyphAdvances = &zero_advance;
    run.glyphOffsets = &zero_offset;
    run.isSideways = FALSE;
    run.bidiLevel = 0;

    IDWriteGlyphRunAnalysis* analysis = nullptr;
    HRESULT hr = eng->factory->CreateGlyphRunAnalysis(
        &run,
        1.0f,
        nullptr,
        DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
        DWRITE_MEASURING_MODE_NATURAL,
        0.0f,
        0.0f,
        &analysis);
    if (FAILED(hr) || !analysis) {
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    RECT bounds{};
    hr = analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds);
    if (FAILED(hr)) {
        analysis->Release();
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }

    if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
        write_u32_le(out_info_16b + 0, 0u);
        write_u32_le(out_info_16b + 4, 0u);
        write_i32_le(out_info_16b + 8, 0);
        write_i32_le(out_info_16b + 12, 0);
        analysis->Release();
        ReleaseSRWLockExclusive(&g_text_lock);
        return 0;
    }

    uint32_t width = static_cast<uint32_t>(bounds.right - bounds.left);
    uint32_t height = static_cast<uint32_t>(bounds.bottom - bounds.top);
    int32_t bearing_x = static_cast<int32_t>(bounds.left);
    int32_t bearing_y = static_cast<int32_t>(-bounds.top);

    write_u32_le(out_info_16b + 0, width);
    write_u32_le(out_info_16b + 4, height);
    write_i32_le(out_info_16b + 8, bearing_x);
    write_i32_le(out_info_16b + 12, bearing_y);

    int64_t required64 = static_cast<int64_t>(width) * static_cast<int64_t>(height);
    if (required64 > INT32_MAX / 3) {
        analysis->Release();
        ReleaseSRWLockExclusive(&g_text_lock);
        return JOYEER_UI_ERR_PLATFORM;
    }
    int32_t required = static_cast<int32_t>(required64);
    if (!out_pixels || out_pixels_cap < required) {
        analysis->Release();
        ReleaseSRWLockExclusive(&g_text_lock);
        return required;
    }

    std::vector<uint8_t> rgb(static_cast<size_t>(required) * 3u, 0u);
    hr = analysis->CreateAlphaTexture(
        DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds, rgb.data(), static_cast<UINT32>(rgb.size()));
    analysis->Release();
    ReleaseSRWLockExclusive(&g_text_lock);
    if (FAILED(hr)) {
        return JOYEER_UI_ERR_PLATFORM;
    }

    for (int32_t i = 0; i < required; ++i) {
        size_t base = static_cast<size_t>(i) * 3u;
        uint32_t sum = static_cast<uint32_t>(rgb[base]) +
                       static_cast<uint32_t>(rgb[base + 1]) +
                       static_cast<uint32_t>(rgb[base + 2]);
        out_pixels[i] = static_cast<uint8_t>((sum + 1u) / 3u);
    }
    return required;
}

} // extern "C"

#endif /* _WIN32 */
