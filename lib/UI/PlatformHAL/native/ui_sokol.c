#ifdef _WIN32

#include "ui_native.h"

#include <stdlib.h>
#include <string.h>

#define SOKOL_IMPL
#define SOKOL_D3D11
#define SOKOL_NO_ENTRY
#include "sokol_gfx.h"

#define JOYEER_UI_INITIAL_INSTANCE_CAP 1024

typedef struct JoyeerVsViewport {
    float width;
    float height;
    float pad0;
    float pad1;
} JoyeerVsViewport;

static const char* const JOYEER_QUAD_VS =
    "cbuffer VsParams : register(b0) {\n"
    "    float4 u_viewport;\n"
    "};\n"
    "struct VsIn {\n"
    "    float2 unit_pos : TEXCOORD0;\n"
    "    float4 bounds : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 background : TEXCOORD3;\n"
    "    float4 border_color : TEXCOORD4;\n"
    "    float4 corner_radii : TEXCOORD5;\n"
    "    float4 border_widths : TEXCOORD6;\n"
    "};\n"
    "struct PsIn {\n"
    "    float4 sv_pos : SV_Position;\n"
    "    float2 pos : TEXCOORD0;\n"
    "    float4 bounds : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 background : TEXCOORD3;\n"
    "    float4 border_color : TEXCOORD4;\n"
    "    float4 corner_radii : TEXCOORD5;\n"
    "    float4 border_widths : TEXCOORD6;\n"
    "};\n"
    "PsIn vs_main(VsIn inp) {\n"
    "    PsIn o;\n"
    "    float2 p = inp.bounds.xy + inp.unit_pos * inp.bounds.zw;\n"
    "    float2 ndc = float2((p.x / u_viewport.x) * 2.0 - 1.0,\n"
    "                        1.0 - (p.y / u_viewport.y) * 2.0);\n"
    "    o.sv_pos = float4(ndc, 0.0, 1.0);\n"
    "    o.pos = p;\n"
    "    o.bounds = inp.bounds;\n"
    "    o.clip = inp.clip;\n"
    "    o.background = inp.background;\n"
    "    o.border_color = inp.border_color;\n"
    "    o.corner_radii = inp.corner_radii;\n"
    "    o.border_widths = inp.border_widths;\n"
    "    return o;\n"
    "}\n";

static const char* const JOYEER_QUAD_PS =
    "struct PsIn {\n"
    "    float4 sv_pos : SV_Position;\n"
    "    float2 pos : TEXCOORD0;\n"
    "    float4 bounds : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 background : TEXCOORD3;\n"
    "    float4 border_color : TEXCOORD4;\n"
    "    float4 corner_radii : TEXCOORD5;\n"
    "    float4 border_widths : TEXCOORD6;\n"
    "};\n"
    "float sd_rounded_box(float2 p, float2 half_size, float4 radii) {\n"
    "    float r = (p.y < 0.0)\n"
    "        ? ((p.x < 0.0) ? radii.x : radii.y)\n"
    "        : ((p.x >= 0.0) ? radii.z : radii.w);\n"
    "    r = clamp(r, 0.0, min(half_size.x, half_size.y));\n"
    "    float2 q = abs(p) - half_size + float2(r, r);\n"
    "    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;\n"
    "}\n"
    "float4 ps_main(PsIn inp) : SV_Target0 {\n"
    "    float clip_alpha = 1.0;\n"
    "    if (inp.clip.z > 0.0 && inp.clip.w > 0.0) {\n"
    "        float2 ch = inp.clip.zw * 0.5;\n"
    "        float2 cp = inp.pos - (inp.clip.xy + ch);\n"
    "        float2 cq = abs(cp) - ch;\n"
    "        float cd = min(max(cq.x, cq.y), 0.0) + length(max(cq, 0.0));\n"
    "        clip_alpha = saturate(0.5 - cd);\n"
    "        if (clip_alpha <= 0.0) discard;\n"
    "    }\n"
    "    float2 half_size = inp.bounds.zw * 0.5;\n"
    "    float2 local_p = inp.pos - (inp.bounds.xy + half_size);\n"
    "    float outer_d = sd_rounded_box(local_p, half_size, inp.corner_radii);\n"
    "    float outer_alpha = saturate(0.5 - outer_d);\n"
    "    if (outer_alpha <= 0.0) discard;\n"
    "    float4 color = inp.background;\n"
    "    float4 bw = inp.border_widths;\n"
    "    if ((bw.x + bw.y + bw.z + bw.w) > 0.0) {\n"
    "        float2 inner_min = inp.bounds.xy + float2(bw.w, bw.x);\n"
    "        float2 inner_size = max(float2(0.0, 0.0), inp.bounds.zw - float2(bw.w + bw.y, bw.x + bw.z));\n"
    "        float2 inner_half = inner_size * 0.5;\n"
    "        float2 inner_p = inp.pos - (inner_min + inner_half);\n"
    "        float4 inner_radii = max(float4(0.0, 0.0, 0.0, 0.0),\n"
    "            inp.corner_radii - float4(max(bw.w, bw.x), max(bw.y, bw.x), max(bw.y, bw.z), max(bw.w, bw.z)));\n"
    "        float inner_d = sd_rounded_box(inner_p, inner_half, inner_radii);\n"
    "        float border_t = saturate(0.5 + inner_d);\n"
    "        color = lerp(inp.background, inp.border_color, border_t);\n"
    "    }\n"
    "    return color * (outer_alpha * clip_alpha);\n"
    "}\n";

static const char* const JOYEER_SHADOW_VS =
    "cbuffer VsParams : register(b0) {\n"
    "    float4 u_viewport;\n"
    "};\n"
    "struct VsIn {\n"
    "    float2 unit_pos : TEXCOORD0;\n"
    "    float4 bounds : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 color : TEXCOORD3;\n"
    "    float4 params : TEXCOORD4;\n"
    "};\n"
    "struct PsIn {\n"
    "    float4 sv_pos : SV_Position;\n"
    "    float2 pos : TEXCOORD0;\n"
    "    float4 bounds : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 color : TEXCOORD3;\n"
    "    float4 params : TEXCOORD4;\n"
    "};\n"
    "PsIn vs_main(VsIn inp) {\n"
    "    PsIn o;\n"
    "    float blur = max(inp.params.y, 0.5);\n"
    "    float pad = blur * 3.0;\n"
    "    float2 shifted_min = inp.bounds.xy + inp.params.zw - float2(pad, pad);\n"
    "    float2 shifted_size = inp.bounds.zw + float2(pad * 2.0, pad * 2.0);\n"
    "    float2 p = shifted_min + inp.unit_pos * shifted_size;\n"
    "    float2 ndc = float2((p.x / u_viewport.x) * 2.0 - 1.0,\n"
    "                        1.0 - (p.y / u_viewport.y) * 2.0);\n"
    "    o.sv_pos = float4(ndc, 0.0, 1.0);\n"
    "    o.pos = p;\n"
    "    o.bounds = float4(inp.bounds.xy + inp.params.zw, inp.bounds.zw);\n"
    "    o.clip = inp.clip;\n"
    "    o.color = inp.color;\n"
    "    o.params = inp.params;\n"
    "    return o;\n"
    "}\n";

// Analytical Gaussian blurred rounded-rectangle shadow (Evan Wallace / GPUI erf approximation).
static const char* const JOYEER_SHADOW_PS =
    "struct PsIn {\n"
    "    float4 sv_pos : SV_Position;\n"
    "    float2 pos : TEXCOORD0;\n"
    "    float4 bounds : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 color : TEXCOORD3;\n"
    "    float4 params : TEXCOORD4;\n"
    "};\n"
    "float2 erf2(float2 x) {\n"
    "    float2 s = sign(x);\n"
    "    float2 a = abs(x);\n"
    "    x = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a;\n"
    "    x *= x;\n"
    "    return s - s / (x * x);\n"
    "}\n"
    "float gaussian(float x, float sigma) {\n"
    "    return exp(-(x * x) / (2.0 * sigma * sigma)) / (2.50662827463 * sigma);\n"
    "}\n"
    "float rounded_box_shadow_x(float x, float y, float sigma, float corner, float2 half_size) {\n"
    "    float delta = min(half_size.y - corner - abs(y), 0.0);\n"
    "    float curved = half_size.x - corner + sqrt(max(0.0, corner * corner - delta * delta));\n"
    "    float2 integral = 0.5 + 0.5 * erf2((x + float2(-curved, curved)) * (0.70710678118 / sigma));\n"
    "    return integral.y - integral.x;\n"
    "}\n"
    "float rounded_box_shadow(float2 lower, float2 upper, float2 pt, float sigma, float corner) {\n"
    "    float2 center = (lower + upper) * 0.5;\n"
    "    float2 half_size = (upper - lower) * 0.5;\n"
    "    float2 p = pt - center;\n"
    "    float low = p.y - half_size.y;\n"
    "    float high = p.y + half_size.y;\n"
    "    float start = clamp(-3.0 * sigma, low, high);\n"
    "    float end_y = clamp(3.0 * sigma, low, high);\n"
    "    float step = (end_y - start) / 4.0;\n"
    "    float y = start + step * 0.5;\n"
    "    float value = 0.0;\n"
    "    [unroll]\n"
    "    for (int i = 0; i < 4; ++i) {\n"
    "        value += rounded_box_shadow_x(p.x, p.y - y, sigma, corner, half_size) * gaussian(y, sigma) * step;\n"
    "        y += step;\n"
    "    }\n"
    "    return value;\n"
    "}\n"
    "float4 ps_main(PsIn inp) : SV_Target0 {\n"
    "    float clip_alpha = 1.0;\n"
    "    if (inp.clip.z > 0.0 && inp.clip.w > 0.0) {\n"
    "        float2 ch = inp.clip.zw * 0.5;\n"
    "        float2 cp = inp.pos - (inp.clip.xy + ch);\n"
    "        float2 cq = abs(cp) - ch;\n"
    "        float cd = min(max(cq.x, cq.y), 0.0) + length(max(cq, 0.0));\n"
    "        clip_alpha = saturate(0.5 - cd);\n"
    "        if (clip_alpha <= 0.0) discard;\n"
    "    }\n"
    "    float sigma = max(inp.params.y * 0.5, 0.5);\n"
    "    float corner = clamp(inp.params.x, 0.0, min(inp.bounds.z, inp.bounds.w) * 0.5);\n"
    "    float a = rounded_box_shadow(inp.bounds.xy, inp.bounds.xy + inp.bounds.zw, inp.pos, sigma, corner);\n"
    "    float alpha = saturate(a) * clip_alpha;\n"
    "    if (alpha <= 0.0) discard;\n"
    "    return inp.color * alpha;\n"
    "}\n";

static const char* const JOYEER_SPRITE_VS =
    "cbuffer VsParams : register(b0) {\n"
    "    float4 u_viewport;\n"
    "};\n"
    "struct VsIn {\n"
    "    float2 unit_pos : TEXCOORD0;\n"
    "    float4 bounds : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 uv_bounds : TEXCOORD3;\n"
    "    float4 color : TEXCOORD4;\n"
    "};\n"
    "struct PsIn {\n"
    "    float4 sv_pos : SV_Position;\n"
    "    float2 pos : TEXCOORD0;\n"
    "    float2 uv : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 color : TEXCOORD3;\n"
    "};\n"
    "PsIn vs_main(VsIn inp) {\n"
    "    PsIn o;\n"
    "    float2 p = inp.bounds.xy + inp.unit_pos * inp.bounds.zw;\n"
    "    float2 ndc = float2((p.x / u_viewport.x) * 2.0 - 1.0,\n"
    "                        1.0 - (p.y / u_viewport.y) * 2.0);\n"
    "    o.sv_pos = float4(ndc, 0.0, 1.0);\n"
    "    o.pos = p;\n"
    "    o.uv = lerp(inp.uv_bounds.xy, inp.uv_bounds.zw, inp.unit_pos);\n"
    "    o.clip = inp.clip;\n"
    "    o.color = inp.color;\n"
    "    return o;\n"
    "}\n";

static const char* const JOYEER_MONO_PS =
    "Texture2D<float> u_atlas : register(t0);\n"
    "SamplerState u_smp : register(s0);\n"
    "struct PsIn {\n"
    "    float4 sv_pos : SV_Position;\n"
    "    float2 pos : TEXCOORD0;\n"
    "    float2 uv : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 color : TEXCOORD3;\n"
    "};\n"
    "float4 ps_main(PsIn inp) : SV_Target0 {\n"
    "    float clip_alpha = 1.0;\n"
    "    if (inp.clip.z > 0.0 && inp.clip.w > 0.0) {\n"
    "        float2 ch = inp.clip.zw * 0.5;\n"
    "        float2 cp = inp.pos - (inp.clip.xy + ch);\n"
    "        float2 cq = abs(cp) - ch;\n"
    "        float cd = min(max(cq.x, cq.y), 0.0) + length(max(cq, 0.0));\n"
    "        clip_alpha = saturate(0.5 - cd);\n"
    "        if (clip_alpha <= 0.0) discard;\n"
    "    }\n"
    "    float mask = u_atlas.Sample(u_smp, inp.uv).r;\n"
    "    float alpha = mask * clip_alpha;\n"
    "    if (alpha <= 0.0) discard;\n"
    "    return inp.color * alpha;\n"
    "}\n";

static const char* const JOYEER_POLY_PS =
    "Texture2D<float4> u_atlas : register(t0);\n"
    "SamplerState u_smp : register(s0);\n"
    "struct PsIn {\n"
    "    float4 sv_pos : SV_Position;\n"
    "    float2 pos : TEXCOORD0;\n"
    "    float2 uv : TEXCOORD1;\n"
    "    float4 clip : TEXCOORD2;\n"
    "    float4 color : TEXCOORD3;\n"
    "};\n"
    "float4 ps_main(PsIn inp) : SV_Target0 {\n"
    "    float clip_alpha = 1.0;\n"
    "    if (inp.clip.z > 0.0 && inp.clip.w > 0.0) {\n"
    "        float2 ch = inp.clip.zw * 0.5;\n"
    "        float2 cp = inp.pos - (inp.clip.xy + ch);\n"
    "        float2 cq = abs(cp) - ch;\n"
    "        float cd = min(max(cq.x, cq.y), 0.0) + length(max(cq, 0.0));\n"
    "        clip_alpha = saturate(0.5 - cd);\n"
    "        if (clip_alpha <= 0.0) discard;\n"
    "    }\n"
    "    float4 texel = u_atlas.Sample(u_smp, inp.uv);\n"
    "    float4 out_col = texel * inp.color * clip_alpha;\n"
    "    if (out_col.a <= 0.0) discard;\n"
    "    return out_col;\n"
    "}\n";

#define JOYEER_UI_MAX_ATLASES 4u

typedef struct JoyeerAtlasSlot {
    bool active;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint8_t* shadow;
    bool dirty;
    uint32_t dirty_x0;
    uint32_t dirty_y0;
    uint32_t dirty_x1;
    uint32_t dirty_y1;
    ID3D11Texture2D* tex;
    sg_image img;
    sg_view view;
} JoyeerAtlasSlot;

typedef struct JoyeerSokolState {
    bool initialized;
    ID3D11Device* d3d_device;
    ID3D11DeviceContext* d3d_context;

    sg_buffer unit_quad_buf;
    sg_sampler atlas_smp;

    sg_shader quad_shd;
    sg_pipeline quad_pip;
    sg_buffer quad_inst_buf;
    size_t quad_inst_cap;

    sg_shader shadow_shd;
    sg_pipeline shadow_pip;
    sg_buffer shadow_inst_buf;
    size_t shadow_inst_cap;

    sg_shader mono_shd;
    sg_pipeline mono_pip;
    sg_buffer mono_inst_buf;
    size_t mono_inst_cap;

    sg_shader poly_shd;
    sg_pipeline poly_pip;
    sg_buffer poly_inst_buf;
    size_t poly_inst_cap;

    JoyeerAtlasSlot atlases[JOYEER_UI_MAX_ATLASES];
} JoyeerSokolState;

static JoyeerSokolState g_sg;

static sg_buffer make_instance_buffer(size_t capacity, size_t stride, const char* label) {
    sg_buffer_desc desc;
    memset(&desc, 0, sizeof(desc));
    desc.size = capacity * stride;
    desc.usage.vertex_buffer = true;
    desc.usage.write_transient = true;
    desc.label = label;
    return sg_make_buffer(&desc);
}

static bool ensure_instance_capacity(
    sg_buffer* buf, size_t* cap, size_t needed, size_t stride, const char* label) {
    if (needed <= *cap && buf->id != SG_INVALID_ID) {
        return true;
    }
    size_t next_cap = *cap > 0 ? *cap : JOYEER_UI_INITIAL_INSTANCE_CAP;
    while (next_cap < needed) {
        if (next_cap > (SIZE_MAX / 2u) / stride) return false;
        next_cap *= 2u;
    }
    if (buf->id != SG_INVALID_ID) {
        sg_destroy_buffer(*buf);
    }
    *buf = make_instance_buffer(next_cap, stride, label);
    if (buf->id == SG_INVALID_ID) {
        *cap = 0;
        return false;
    }
    *cap = next_cap;
    return true;
}

static sg_blend_state premultiplied_blend(void) {
    sg_blend_state b;
    memset(&b, 0, sizeof(b));
    b.enabled = true;
    b.src_factor_rgb = SG_BLENDFACTOR_ONE;
    b.dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    b.op_rgb = SG_BLENDOP_ADD;
    b.src_factor_alpha = SG_BLENDFACTOR_ONE;
    b.dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    b.op_alpha = SG_BLENDOP_ADD;
    return b;
}

bool joyeer_ui_internal_renderer_acquire(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (g_sg.initialized) return true;
    if (!device || !context) return false;

    memset(&g_sg, 0, sizeof(g_sg));
    g_sg.d3d_device = device;
    g_sg.d3d_context = context;

    sg_desc desc;
    memset(&desc, 0, sizeof(desc));
    desc.environment.defaults.color_format = SG_PIXELFORMAT_BGRA8;
    desc.environment.defaults.depth_format = SG_PIXELFORMAT_NONE;
    desc.environment.defaults.sample_count = 1;
    desc.environment.d3d11.device = device;
    desc.environment.d3d11.device_context = context;
    sg_setup(&desc);
    if (!sg_isvalid()) {
        return false;
    }

    const float unit_quad[8] = {
        0.0f, 0.0f,
        1.0f, 0.0f,
        0.0f, 1.0f,
        1.0f, 1.0f,
    };
    sg_buffer_desc vbuf_desc;
    memset(&vbuf_desc, 0, sizeof(vbuf_desc));
    vbuf_desc.usage.vertex_buffer = true;
    vbuf_desc.data.ptr = unit_quad;
    vbuf_desc.data.size = sizeof(unit_quad);
    vbuf_desc.label = "joyeer_unit_quad";
    g_sg.unit_quad_buf = sg_make_buffer(&vbuf_desc);

    // Quad shader & pipeline
    sg_shader_desc qshd;
    memset(&qshd, 0, sizeof(qshd));
    qshd.vertex_func.source = JOYEER_QUAD_VS;
    qshd.vertex_func.entry = "vs_main";
    qshd.vertex_func.d3d11_target = "vs_4_0";
    qshd.fragment_func.source = JOYEER_QUAD_PS;
    qshd.fragment_func.entry = "ps_main";
    qshd.fragment_func.d3d11_target = "ps_4_0";
    for (uint8_t i = 0; i < 7; ++i) {
        qshd.attrs[i].base_type = SG_SHADERATTRBASETYPE_FLOAT;
        qshd.attrs[i].hlsl_sem_name = "TEXCOORD";
        qshd.attrs[i].hlsl_sem_index = i;
    }
    qshd.uniform_blocks[0].stage = SG_SHADERSTAGE_VERTEX;
    qshd.uniform_blocks[0].size = sizeof(JoyeerVsViewport);
    qshd.uniform_blocks[0].hlsl_register_b_n = 0;
    qshd.label = "joyeer_quad_shader";
    g_sg.quad_shd = sg_make_shader(&qshd);

    sg_pipeline_desc qpip;
    memset(&qpip, 0, sizeof(qpip));
    qpip.shader = g_sg.quad_shd;
    qpip.primitive_type = SG_PRIMITIVETYPE_TRIANGLE_STRIP;
    qpip.cull_mode = SG_CULLMODE_NONE;
    qpip.layout.buffers[0].stride = 8;
    qpip.layout.buffers[0].step_func = SG_VERTEXSTEP_PER_VERTEX;
    qpip.layout.buffers[1].stride = JOYEER_UI_QUAD_BYTES;
    qpip.layout.buffers[1].step_func = SG_VERTEXSTEP_PER_INSTANCE;
    qpip.layout.attrs[0].buffer_index = 0;
    qpip.layout.attrs[0].offset = 0;
    qpip.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT2;
    for (int i = 0; i < 6; ++i) {
        qpip.layout.attrs[i + 1].buffer_index = 1;
        qpip.layout.attrs[i + 1].offset = i * 16;
        qpip.layout.attrs[i + 1].format = SG_VERTEXFORMAT_FLOAT4;
    }
    qpip.color_count = 1;
    qpip.colors[0].pixel_format = SG_PIXELFORMAT_BGRA8;
    qpip.colors[0].blend = premultiplied_blend();
    qpip.label = "joyeer_quad_pipeline";
    g_sg.quad_pip = sg_make_pipeline(&qpip);

    // Shadow shader & pipeline
    sg_shader_desc sshd;
    memset(&sshd, 0, sizeof(sshd));
    sshd.vertex_func.source = JOYEER_SHADOW_VS;
    sshd.vertex_func.entry = "vs_main";
    sshd.vertex_func.d3d11_target = "vs_4_0";
    sshd.fragment_func.source = JOYEER_SHADOW_PS;
    sshd.fragment_func.entry = "ps_main";
    sshd.fragment_func.d3d11_target = "ps_4_0";
    for (uint8_t i = 0; i < 5; ++i) {
        sshd.attrs[i].base_type = SG_SHADERATTRBASETYPE_FLOAT;
        sshd.attrs[i].hlsl_sem_name = "TEXCOORD";
        sshd.attrs[i].hlsl_sem_index = i;
    }
    sshd.uniform_blocks[0].stage = SG_SHADERSTAGE_VERTEX;
    sshd.uniform_blocks[0].size = sizeof(JoyeerVsViewport);
    sshd.uniform_blocks[0].hlsl_register_b_n = 0;
    sshd.label = "joyeer_shadow_shader";
    g_sg.shadow_shd = sg_make_shader(&sshd);

    sg_pipeline_desc spip;
    memset(&spip, 0, sizeof(spip));
    spip.shader = g_sg.shadow_shd;
    spip.primitive_type = SG_PRIMITIVETYPE_TRIANGLE_STRIP;
    spip.cull_mode = SG_CULLMODE_NONE;
    spip.layout.buffers[0].stride = 8;
    spip.layout.buffers[0].step_func = SG_VERTEXSTEP_PER_VERTEX;
    spip.layout.buffers[1].stride = JOYEER_UI_SHADOW_BYTES;
    spip.layout.buffers[1].step_func = SG_VERTEXSTEP_PER_INSTANCE;
    spip.layout.attrs[0].buffer_index = 0;
    spip.layout.attrs[0].offset = 0;
    spip.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT2;
    for (int i = 0; i < 4; ++i) {
        spip.layout.attrs[i + 1].buffer_index = 1;
        spip.layout.attrs[i + 1].offset = i * 16;
        spip.layout.attrs[i + 1].format = SG_VERTEXFORMAT_FLOAT4;
    }
    spip.color_count = 1;
    spip.colors[0].pixel_format = SG_PIXELFORMAT_BGRA8;
    spip.colors[0].blend = premultiplied_blend();
    spip.label = "joyeer_shadow_pipeline";
    g_sg.shadow_pip = sg_make_pipeline(&spip);

    g_sg.quad_inst_buf = make_instance_buffer(
        JOYEER_UI_INITIAL_INSTANCE_CAP, JOYEER_UI_QUAD_BYTES, "joyeer_quad_instances");
    g_sg.quad_inst_cap = JOYEER_UI_INITIAL_INSTANCE_CAP;
    g_sg.shadow_inst_buf = make_instance_buffer(
        JOYEER_UI_INITIAL_INSTANCE_CAP, JOYEER_UI_SHADOW_BYTES, "joyeer_shadow_instances");
    g_sg.shadow_inst_cap = JOYEER_UI_INITIAL_INSTANCE_CAP;

    // Linear clamp sampler for glyph / sprite atlases.
    sg_sampler_desc smp_desc;
    memset(&smp_desc, 0, sizeof(smp_desc));
    smp_desc.min_filter = SG_FILTER_LINEAR;
    smp_desc.mag_filter = SG_FILTER_LINEAR;
    smp_desc.wrap_u = SG_WRAP_CLAMP_TO_EDGE;
    smp_desc.wrap_v = SG_WRAP_CLAMP_TO_EDGE;
    smp_desc.label = "joyeer_atlas_sampler";
    g_sg.atlas_smp = sg_make_sampler(&smp_desc);

    // MonochromeSprite shader & pipeline (R8_UNORM atlas)
    sg_shader_desc mshd;
    memset(&mshd, 0, sizeof(mshd));
    mshd.vertex_func.source = JOYEER_SPRITE_VS;
    mshd.vertex_func.entry = "vs_main";
    mshd.vertex_func.d3d11_target = "vs_4_0";
    mshd.fragment_func.source = JOYEER_MONO_PS;
    mshd.fragment_func.entry = "ps_main";
    mshd.fragment_func.d3d11_target = "ps_4_0";
    for (uint8_t i = 0; i < 5; ++i) {
        mshd.attrs[i].base_type = SG_SHADERATTRBASETYPE_FLOAT;
        mshd.attrs[i].hlsl_sem_name = "TEXCOORD";
        mshd.attrs[i].hlsl_sem_index = i;
    }
    mshd.uniform_blocks[0].stage = SG_SHADERSTAGE_VERTEX;
    mshd.uniform_blocks[0].size = sizeof(JoyeerVsViewport);
    mshd.uniform_blocks[0].hlsl_register_b_n = 0;
    mshd.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;
    mshd.views[0].texture.image_type = SG_IMAGETYPE_2D;
    mshd.views[0].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
    mshd.views[0].texture.hlsl_register_t_n = 0;
    mshd.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;
    mshd.samplers[0].sampler_type = SG_SAMPLERTYPE_FILTERING;
    mshd.samplers[0].hlsl_register_s_n = 0;
    mshd.texture_sampler_pairs[0].stage = SG_SHADERSTAGE_FRAGMENT;
    mshd.texture_sampler_pairs[0].view_slot = 0;
    mshd.texture_sampler_pairs[0].sampler_slot = 0;
    mshd.label = "joyeer_mono_sprite_shader";
    g_sg.mono_shd = sg_make_shader(&mshd);

    sg_pipeline_desc mpip;
    memset(&mpip, 0, sizeof(mpip));
    mpip.shader = g_sg.mono_shd;
    mpip.primitive_type = SG_PRIMITIVETYPE_TRIANGLE_STRIP;
    mpip.cull_mode = SG_CULLMODE_NONE;
    mpip.layout.buffers[0].stride = 8;
    mpip.layout.buffers[0].step_func = SG_VERTEXSTEP_PER_VERTEX;
    mpip.layout.buffers[1].stride = JOYEER_UI_MONO_SPRITE_BYTES;
    mpip.layout.buffers[1].step_func = SG_VERTEXSTEP_PER_INSTANCE;
    mpip.layout.attrs[0].buffer_index = 0;
    mpip.layout.attrs[0].offset = 0;
    mpip.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT2;
    for (int i = 0; i < 4; ++i) {
        mpip.layout.attrs[i + 1].buffer_index = 1;
        mpip.layout.attrs[i + 1].offset = i * 16;
        mpip.layout.attrs[i + 1].format = SG_VERTEXFORMAT_FLOAT4;
    }
    mpip.color_count = 1;
    mpip.colors[0].pixel_format = SG_PIXELFORMAT_BGRA8;
    mpip.colors[0].blend = premultiplied_blend();
    mpip.label = "joyeer_mono_sprite_pipeline";
    g_sg.mono_pip = sg_make_pipeline(&mpip);

    // PolychromeSprite shader & pipeline (BGRA8_UNORM atlas)
    sg_shader_desc pshd = mshd;
    pshd.fragment_func.source = JOYEER_POLY_PS;
    pshd.label = "joyeer_poly_sprite_shader";
    g_sg.poly_shd = sg_make_shader(&pshd);

    sg_pipeline_desc ppip = mpip;
    ppip.shader = g_sg.poly_shd;
    ppip.layout.buffers[1].stride = JOYEER_UI_POLY_SPRITE_BYTES;
    ppip.label = "joyeer_poly_sprite_pipeline";
    g_sg.poly_pip = sg_make_pipeline(&ppip);

    g_sg.mono_inst_buf = make_instance_buffer(
        JOYEER_UI_INITIAL_INSTANCE_CAP, JOYEER_UI_MONO_SPRITE_BYTES, "joyeer_mono_instances");
    g_sg.mono_inst_cap = JOYEER_UI_INITIAL_INSTANCE_CAP;
    g_sg.poly_inst_buf = make_instance_buffer(
        JOYEER_UI_INITIAL_INSTANCE_CAP, JOYEER_UI_POLY_SPRITE_BYTES, "joyeer_poly_instances");
    g_sg.poly_inst_cap = JOYEER_UI_INITIAL_INSTANCE_CAP;

    if (sg_query_buffer_state(g_sg.unit_quad_buf) != SG_RESOURCESTATE_VALID ||
        sg_query_sampler_state(g_sg.atlas_smp) != SG_RESOURCESTATE_VALID ||
        sg_query_shader_state(g_sg.quad_shd) != SG_RESOURCESTATE_VALID ||
        sg_query_pipeline_state(g_sg.quad_pip) != SG_RESOURCESTATE_VALID ||
        sg_query_shader_state(g_sg.shadow_shd) != SG_RESOURCESTATE_VALID ||
        sg_query_pipeline_state(g_sg.shadow_pip) != SG_RESOURCESTATE_VALID ||
        sg_query_shader_state(g_sg.mono_shd) != SG_RESOURCESTATE_VALID ||
        sg_query_pipeline_state(g_sg.mono_pip) != SG_RESOURCESTATE_VALID ||
        sg_query_shader_state(g_sg.poly_shd) != SG_RESOURCESTATE_VALID ||
        sg_query_pipeline_state(g_sg.poly_pip) != SG_RESOURCESTATE_VALID ||
        sg_query_buffer_state(g_sg.quad_inst_buf) != SG_RESOURCESTATE_VALID ||
        sg_query_buffer_state(g_sg.shadow_inst_buf) != SG_RESOURCESTATE_VALID ||
        sg_query_buffer_state(g_sg.mono_inst_buf) != SG_RESOURCESTATE_VALID ||
        sg_query_buffer_state(g_sg.poly_inst_buf) != SG_RESOURCESTATE_VALID) {
        sg_shutdown();
        memset(&g_sg, 0, sizeof(g_sg));
        return false;
    }

    g_sg.initialized = true;
    return true;
}

static void destroy_atlas_slot(JoyeerAtlasSlot* slot) {
    if (!slot || !slot->active) return;
    if (slot->view.id != SG_INVALID_ID) {
        sg_destroy_view(slot->view);
    }
    if (slot->img.id != SG_INVALID_ID) {
        sg_destroy_image(slot->img);
    }
    if (slot->tex) {
        slot->tex->lpVtbl->Release(slot->tex);
    }
    free(slot->shadow);
    memset(slot, 0, sizeof(*slot));
}

// Coalesces all CPU shadow writes for an atlas into at most one D3D11 UpdateSubresource per frame.
static void flush_dirty_atlas(JoyeerAtlasSlot* slot) {
    if (!slot || !slot->active || !slot->dirty || !slot->tex || !slot->shadow || !g_sg.d3d_context) {
        return;
    }
    if (slot->dirty_x1 <= slot->dirty_x0 || slot->dirty_y1 <= slot->dirty_y0) {
        slot->dirty = false;
        return;
    }
    const uint32_t bpp = (slot->format == JOYEER_UI_ATLAS_FORMAT_R8) ? 1u : 4u;
    const size_t row_pitch = (size_t)slot->width * (size_t)bpp;
    D3D11_BOX box;
    box.left = slot->dirty_x0;
    box.top = slot->dirty_y0;
    box.front = 0;
    box.right = slot->dirty_x1;
    box.bottom = slot->dirty_y1;
    box.back = 1;
    const uint8_t* src = slot->shadow +
        ((size_t)slot->dirty_y0 * (size_t)slot->width + (size_t)slot->dirty_x0) * (size_t)bpp;
    g_sg.d3d_context->lpVtbl->UpdateSubresource(
        g_sg.d3d_context,
        (ID3D11Resource*)slot->tex,
        0,
        &box,
        src,
        (UINT)row_pitch,
        0);
    slot->dirty = false;
}

void joyeer_ui_internal_renderer_release(void) {
    if (!g_sg.initialized) return;
    for (uint32_t i = 0; i < JOYEER_UI_MAX_ATLASES; ++i) {
        destroy_atlas_slot(&g_sg.atlases[i]);
    }
    sg_shutdown();
    memset(&g_sg, 0, sizeof(g_sg));
}

int32_t joyeer_ui_internal_atlas_create(
    uint32_t atlas_id, uint32_t width, uint32_t height, uint32_t format) {
    if (!g_sg.initialized || !g_sg.d3d_device) {
        return JOYEER_UI_ERR_PLATFORM;
    }
    if (atlas_id == 0 || atlas_id > JOYEER_UI_MAX_ATLASES ||
        width == 0 || height == 0 || width > 8192u || height > 8192u ||
        (format != JOYEER_UI_ATLAS_FORMAT_R8 && format != JOYEER_UI_ATLAS_FORMAT_BGRA8)) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    JoyeerAtlasSlot* slot = &g_sg.atlases[atlas_id - 1u];
    destroy_atlas_slot(slot);

    const uint32_t bpp = (format == JOYEER_UI_ATLAS_FORMAT_R8) ? 1u : 4u;
    const size_t total_bytes = (size_t)width * (size_t)height * (size_t)bpp;
    uint8_t* shadow = (uint8_t*)calloc(1, total_bytes);
    if (!shadow) {
        return JOYEER_UI_ERR_PLATFORM;
    }

    D3D11_TEXTURE2D_DESC tdesc;
    memset(&tdesc, 0, sizeof(tdesc));
    tdesc.Width = width;
    tdesc.Height = height;
    tdesc.MipLevels = 1;
    tdesc.ArraySize = 1;
    tdesc.Format = (format == JOYEER_UI_ATLAS_FORMAT_R8)
        ? DXGI_FORMAT_R8_UNORM
        : DXGI_FORMAT_B8G8R8A8_UNORM;
    tdesc.SampleDesc.Count = 1;
    tdesc.SampleDesc.Quality = 0;
    tdesc.Usage = D3D11_USAGE_DEFAULT;
    tdesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init_data;
    memset(&init_data, 0, sizeof(init_data));
    init_data.pSysMem = shadow;
    init_data.SysMemPitch = width * bpp;

    ID3D11Texture2D* tex = NULL;
    HRESULT hr = g_sg.d3d_device->lpVtbl->CreateTexture2D(
        g_sg.d3d_device, &tdesc, &init_data, &tex);
    if (FAILED(hr) || !tex) {
        free(shadow);
        return JOYEER_UI_ERR_PLATFORM;
    }

    sg_image_desc idesc;
    memset(&idesc, 0, sizeof(idesc));
    idesc.type = SG_IMAGETYPE_2D;
    idesc.width = (int)width;
    idesc.height = (int)height;
    idesc.num_mipmaps = 1;
    idesc.pixel_format = (format == JOYEER_UI_ATLAS_FORMAT_R8)
        ? SG_PIXELFORMAT_R8
        : SG_PIXELFORMAT_BGRA8;
    idesc.d3d11_texture = tex;
    idesc.label = "joyeer_atlas_texture";
    sg_image img = sg_make_image(&idesc);
    if (sg_query_image_state(img) != SG_RESOURCESTATE_VALID) {
        tex->lpVtbl->Release(tex);
        free(shadow);
        return JOYEER_UI_ERR_PLATFORM;
    }

    sg_view_desc vdesc;
    memset(&vdesc, 0, sizeof(vdesc));
    vdesc.texture.image = img;
    vdesc.label = "joyeer_atlas_view";
    sg_view view = sg_make_view(&vdesc);
    if (sg_query_view_state(view) != SG_RESOURCESTATE_VALID) {
        sg_destroy_image(img);
        tex->lpVtbl->Release(tex);
        free(shadow);
        return JOYEER_UI_ERR_PLATFORM;
    }

    slot->active = true;
    slot->width = width;
    slot->height = height;
    slot->format = format;
    slot->shadow = shadow;
    slot->dirty = false;
    slot->dirty_x0 = 0;
    slot->dirty_y0 = 0;
    slot->dirty_x1 = 0;
    slot->dirty_y1 = 0;
    slot->tex = tex;
    slot->img = img;
    slot->view = view;
    return JOYEER_UI_OK;
}

int32_t joyeer_ui_internal_atlas_upload(
    uint32_t atlas_id,
    uint32_t x, uint32_t y, uint32_t width, uint32_t height,
    const uint8_t* pixels, int64_t pixels_len) {
    if (!g_sg.initialized || !g_sg.d3d_context) {
        return JOYEER_UI_ERR_PLATFORM;
    }
    if (atlas_id == 0 || atlas_id > JOYEER_UI_MAX_ATLASES ||
        width == 0 || height == 0 || !pixels || pixels_len <= 0) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    JoyeerAtlasSlot* slot = &g_sg.atlases[atlas_id - 1u];
    if (!slot->active || !slot->tex || !slot->shadow) {
        return JOYEER_UI_ERR_INVALID_HANDLE;
    }
    if (x > slot->width || y > slot->height ||
        width > slot->width - x || height > slot->height - y) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    const uint32_t bpp = (slot->format == JOYEER_UI_ATLAS_FORMAT_R8) ? 1u : 4u;
    const int64_t required = (int64_t)width * (int64_t)height * (int64_t)bpp;
    if (pixels_len < required) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }

    const size_t src_row_bytes = (size_t)width * (size_t)bpp;
    const size_t dst_row_bytes = (size_t)slot->width * (size_t)bpp;
    for (uint32_t row = 0; row < height; ++row) {
        uint8_t* dst = slot->shadow + ((size_t)(y + row) * dst_row_bytes) + ((size_t)x * (size_t)bpp);
        memcpy(dst, pixels + (size_t)row * src_row_bytes, src_row_bytes);
    }

    const uint32_t rx1 = x + width;
    const uint32_t ry1 = y + height;
    if (!slot->dirty) {
        slot->dirty = true;
        slot->dirty_x0 = x;
        slot->dirty_y0 = y;
        slot->dirty_x1 = rx1;
        slot->dirty_y1 = ry1;
    } else {
        if (x < slot->dirty_x0) slot->dirty_x0 = x;
        if (y < slot->dirty_y0) slot->dirty_y0 = y;
        if (rx1 > slot->dirty_x1) slot->dirty_x1 = rx1;
        if (ry1 > slot->dirty_y1) slot->dirty_y1 = ry1;
    }
    return JOYEER_UI_OK;
}

bool joyeer_ui_internal_renderer_window_attach(JoyeerUiWindow* win) {
    if (!win) return false;
    win->renderer.width = win->swapchain_width;
    win->renderer.height = win->swapchain_height;
    return true;
}

void joyeer_ui_internal_renderer_window_detach(JoyeerUiWindow* win) {
    if (!win) return;
    win->renderer.width = 0;
    win->renderer.height = 0;
}

int32_t joyeer_ui_internal_renderer_submit(
    JoyeerUiWindow* win,
    float clear_r, float clear_g, float clear_b, float clear_a,
    const uint8_t* quads, int64_t quad_count,
    const uint8_t* shadows, int64_t shadow_count,
    const uint8_t* mono_sprites, int64_t mono_count,
    const uint8_t* poly_sprites, int64_t poly_count) {
    if (!g_sg.initialized || !win || !win->swapchain) {
        return JOYEER_UI_ERR_PLATFORM;
    }
    if (mono_count > 0 && (!g_sg.atlases[0].active || g_sg.atlases[0].format != JOYEER_UI_ATLAS_FORMAT_R8)) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }
    if (poly_count > 0 && (!g_sg.atlases[1].active || g_sg.atlases[1].format != JOYEER_UI_ATLAS_FORMAT_BGRA8)) {
        return JOYEER_UI_ERR_INVALID_ARGUMENT;
    }
    // Minimized window has 0x0 client size: succeed without drawing.
    if (win->physical_width == 0 || win->physical_height == 0) {
        return JOYEER_UI_OK;
    }
    if (!joyeer_ui_internal_resize_swapchain(win, win->physical_width, win->physical_height)) {
        return JOYEER_UI_ERR_PLATFORM;
    }
    if (!win->rtv) {
        return JOYEER_UI_ERR_PLATFORM;
    }

    if (shadow_count > 0) {
        if (!ensure_instance_capacity(
                &g_sg.shadow_inst_buf, &g_sg.shadow_inst_cap,
                (size_t)shadow_count, JOYEER_UI_SHADOW_BYTES, "joyeer_shadow_instances")) {
            return JOYEER_UI_ERR_PLATFORM;
        }
        sg_write_buffer_desc wb;
        memset(&wb, 0, sizeof(wb));
        wb.src.data.ptr = shadows;
        wb.src.data.size = (size_t)shadow_count * JOYEER_UI_SHADOW_BYTES;
        wb.dst.buffer = g_sg.shadow_inst_buf;
        wb.dst.offset = 0;
        sg_write_buffer_transient(&wb);
    }

    if (quad_count > 0) {
        if (!ensure_instance_capacity(
                &g_sg.quad_inst_buf, &g_sg.quad_inst_cap,
                (size_t)quad_count, JOYEER_UI_QUAD_BYTES, "joyeer_quad_instances")) {
            return JOYEER_UI_ERR_PLATFORM;
        }
        sg_write_buffer_desc wb;
        memset(&wb, 0, sizeof(wb));
        wb.src.data.ptr = quads;
        wb.src.data.size = (size_t)quad_count * JOYEER_UI_QUAD_BYTES;
        wb.dst.buffer = g_sg.quad_inst_buf;
        wb.dst.offset = 0;
        sg_write_buffer_transient(&wb);
    }

    if (mono_count > 0) {
        if (!ensure_instance_capacity(
                &g_sg.mono_inst_buf, &g_sg.mono_inst_cap,
                (size_t)mono_count, JOYEER_UI_MONO_SPRITE_BYTES, "joyeer_mono_instances")) {
            return JOYEER_UI_ERR_PLATFORM;
        }
        sg_write_buffer_desc wb;
        memset(&wb, 0, sizeof(wb));
        wb.src.data.ptr = mono_sprites;
        wb.src.data.size = (size_t)mono_count * JOYEER_UI_MONO_SPRITE_BYTES;
        wb.dst.buffer = g_sg.mono_inst_buf;
        wb.dst.offset = 0;
        sg_write_buffer_transient(&wb);
    }

    if (poly_count > 0) {
        if (!ensure_instance_capacity(
                &g_sg.poly_inst_buf, &g_sg.poly_inst_cap,
                (size_t)poly_count, JOYEER_UI_POLY_SPRITE_BYTES, "joyeer_poly_instances")) {
            return JOYEER_UI_ERR_PLATFORM;
        }
        sg_write_buffer_desc wb;
        memset(&wb, 0, sizeof(wb));
        wb.src.data.ptr = poly_sprites;
        wb.src.data.size = (size_t)poly_count * JOYEER_UI_POLY_SPRITE_BYTES;
        wb.dst.buffer = g_sg.poly_inst_buf;
        wb.dst.offset = 0;
        sg_write_buffer_transient(&wb);
    }

    if (mono_count > 0) {
        flush_dirty_atlas(&g_sg.atlases[0]);
    }
    if (poly_count > 0) {
        flush_dirty_atlas(&g_sg.atlases[1]);
    }

    sg_pass pass;
    memset(&pass, 0, sizeof(pass));
    pass.action.colors[0].load_action = SG_LOADACTION_CLEAR;
    pass.action.colors[0].store_action = SG_STOREACTION_STORE;
    pass.action.colors[0].clear_value.r = clear_r;
    pass.action.colors[0].clear_value.g = clear_g;
    pass.action.colors[0].clear_value.b = clear_b;
    pass.action.colors[0].clear_value.a = clear_a;
    pass.swapchain.width = (int)win->swapchain_width;
    pass.swapchain.height = (int)win->swapchain_height;
    pass.swapchain.sample_count = 1;
    pass.swapchain.color_format = SG_PIXELFORMAT_BGRA8;
    pass.swapchain.depth_format = SG_PIXELFORMAT_NONE;
    pass.swapchain.d3d11.render_view = win->rtv;

    JoyeerVsViewport vp;
    vp.width = (float)win->swapchain_width;
    vp.height = (float)win->swapchain_height;
    vp.pad0 = 0.0f;
    vp.pad1 = 0.0f;
    sg_range vp_range;
    vp_range.ptr = &vp;
    vp_range.size = sizeof(vp);

    sg_begin_pass(&pass);

    if (shadow_count > 0) {
        sg_bindings bind;
        memset(&bind, 0, sizeof(bind));
        bind.vertex_buffers[0] = g_sg.unit_quad_buf;
        bind.vertex_buffers[1] = g_sg.shadow_inst_buf;
        sg_apply_pipeline(g_sg.shadow_pip);
        sg_apply_bindings(&bind);
        sg_apply_uniforms(0, &vp_range);
        sg_draw(0, 4, (int)shadow_count);
    }

    if (quad_count > 0) {
        sg_bindings bind;
        memset(&bind, 0, sizeof(bind));
        bind.vertex_buffers[0] = g_sg.unit_quad_buf;
        bind.vertex_buffers[1] = g_sg.quad_inst_buf;
        sg_apply_pipeline(g_sg.quad_pip);
        sg_apply_bindings(&bind);
        sg_apply_uniforms(0, &vp_range);
        sg_draw(0, 4, (int)quad_count);
    }

    if (mono_count > 0) {
        sg_bindings bind;
        memset(&bind, 0, sizeof(bind));
        bind.vertex_buffers[0] = g_sg.unit_quad_buf;
        bind.vertex_buffers[1] = g_sg.mono_inst_buf;
        bind.views[0] = g_sg.atlases[0].view;
        bind.samplers[0] = g_sg.atlas_smp;
        sg_apply_pipeline(g_sg.mono_pip);
        sg_apply_bindings(&bind);
        sg_apply_uniforms(0, &vp_range);
        sg_draw(0, 4, (int)mono_count);
    }

    if (poly_count > 0) {
        sg_bindings bind;
        memset(&bind, 0, sizeof(bind));
        bind.vertex_buffers[0] = g_sg.unit_quad_buf;
        bind.vertex_buffers[1] = g_sg.poly_inst_buf;
        bind.views[0] = g_sg.atlases[1].view;
        bind.samplers[0] = g_sg.atlas_smp;
        sg_apply_pipeline(g_sg.poly_pip);
        sg_apply_bindings(&bind);
        sg_apply_uniforms(0, &vp_range);
        sg_draw(0, 4, (int)poly_count);
    }

    sg_end_pass();
    sg_commit();

    UINT sync_interval = (win->flags & JOYEER_UI_WINDOW_HIDDEN) != 0 ? 0u : 1u;
    HRESULT hr = win->swapchain->lpVtbl->Present(win->swapchain, sync_interval, 0);
    if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) {
        return JOYEER_UI_ERR_PLATFORM;
    }
    return JOYEER_UI_OK;
}

#endif /* _WIN32 */
