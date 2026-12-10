#include "runtime/renderer_d3d11.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace spyro3::runtime {

using Microsoft::WRL::ComPtr;

namespace {

struct D3D11Vertex {
    float pos[2];
    float col[3];
    float uv[2];
    u32   clut_tpage;
    u32   flags;      // bit0 textured, bit1 raw texture, bit2 clamp to uv_lim
    u32   tex_win;
    float uv_lim[4];  // umin, vmin, umax, vmax (inclusive texel range)
};

struct alignas(16) FrameCB {
    float disp_rect[4]; // x, y, w, h
};

struct DrawBatch {
    u32  start_vtx = 0;
    u32  vtx_count = 0;
    s16  clip_x1 = 0, clip_y1 = 0, clip_x2 = 1023, clip_y2 = 511;
    bool semi_transp = false;
    bool textured = false;
    bool direct_vram = false;
    u8   abr = 0;
};

const char* kPsxShaderSource = R"HLSL(
cbuffer FrameCB : register(b0) {
    float4 dispRect;   // xy = origin, zw = size
};

Texture2D<uint> vramTex : register(t0);

struct VSIn {
    float2 pos       : POSITION;
    float3 col       : COLOR;
    float2 uv        : TEXCOORD0;
    uint   clutTpage : TEXCOORD1;
    uint   flags     : TEXCOORD2;
    uint   texWin    : TEXCOORD3;
    float4 uvLim     : TEXCOORD4;
};

struct PSIn {
    float4 pos       : SV_POSITION;
    float3 col       : COLOR;
    float2 uv        : TEXCOORD0;
    nointerpolation uint clutTpage : TEXCOORD1;
    nointerpolation uint flags     : TEXCOORD2;
    nointerpolation uint texWin    : TEXCOORD3;
    nointerpolation float4 uvLim   : TEXCOORD4;
};

PSIn VSMain_HD(VSIn i) {
    PSIn o;
    float nx = ((i.pos.x - dispRect.x) / max(1.0, dispRect.z)) * 2.0 - 1.0;
    float ny = 1.0 - ((i.pos.y - dispRect.y) / max(1.0, dispRect.w)) * 2.0;
    o.pos = float4(nx, ny, 0.0, 1.0);
    o.col = i.col;
    o.uv = i.uv;
    o.clutTpage = i.clutTpage;
    o.flags = i.flags;
    o.texWin = i.texWin;
    o.uvLim = i.uvLim;
    return o;
}

PSIn VSMain_Blit(VSIn i) {
    PSIn o;
    o.pos = float4(i.pos, 0.0, 1.0);
    o.col = i.col;
    o.uv = i.uv;
    o.clutTpage = i.clutTpage;
    o.flags = i.flags;
    o.texWin = i.texWin;
    o.uvLim = i.uvLim;
    return o;
}

float3 rgb555_to_float3(uint c) {
    uint r5 = c & 31u;
    uint g5 = (c >> 5u) & 31u;
    uint b5 = (c >> 10u) & 31u;
    float r = float((r5 << 3u) | (r5 >> 2u)) * (1.0 / 255.0);
    float g = float((g5 << 3u) | (g5 >> 2u)) * (1.0 / 255.0);
    float b = float((b5 << 3u) | (b5 >> 2u)) * (1.0 / 255.0);
    return float3(r, g, b);
}

uint sample_psx_texel(PSIn i) {
    float2 uvf = floor(i.uv);
    // UV limits: upscaled edge pixels can interpolate a hair outside the primitive's texel range
    // and pick up the neighbouring texel (seams in HUD digits, stray rows above icons). Clamp to it.
    if ((i.flags & 4u) != 0u) uvf = clamp(uvf, i.uvLim.xy, i.uvLim.zw);
    uint u = asuint(int(uvf.x)) & 255u;
    uint v = asuint(int(uvf.y)) & 255u;

    if (i.texWin != 0u) {
        uint mx = (i.texWin & 31u) * 8u;
        uint my = ((i.texWin >> 5u) & 31u) * 8u;
        uint ox = ((i.texWin >> 10u) & 31u) * 8u;
        uint oy = ((i.texWin >> 15u) & 31u) * 8u;
        u = (u & ~mx) | (ox & mx);
        v = (v & ~my) | (oy & my);
    }

    uint clut   = i.clutTpage & 0xFFFFu;
    uint tpage  = (i.clutTpage >> 16u) & 0xFFFFu;
    uint txBase = (tpage & 15u) * 64u;
    uint tyBase = ((tpage >> 4u) & 1u) * 256u;
    uint depth  = (tpage >> 7u) & 3u;
    uint clutX  = (clut & 63u) * 16u;
    uint clutY  = (clut >> 6u) & 511u;

    if (depth == 0u) {
        uint vx = (txBase + (u >> 2u)) & 1023u;
        uint vy = (tyBase + v) & 511u;
        uint word = vramTex.Load(int3(vx, vy, 0));
        uint idx = (word >> ((u & 3u) * 4u)) & 15u;
        return vramTex.Load(int3((clutX + idx) & 1023u, clutY, 0));
    } else if (depth == 1u) {
        uint vx = (txBase + (u >> 1u)) & 1023u;
        uint vy = (tyBase + v) & 511u;
        uint word = vramTex.Load(int3(vx, vy, 0));
        uint idx = (word >> ((u & 1u) * 8u)) & 255u;
        return vramTex.Load(int3((clutX + idx) & 1023u, clutY, 0));
    } else {
        uint vx = (txBase + u) & 1023u;
        uint vy = (tyBase + v) & 511u;
        return vramTex.Load(int3(vx, vy, 0));
    }
}

float4 shade_texel(uint texel, PSIn i) {
    float3 rgb = rgb555_to_float3(texel);
    if ((i.flags & 2u) == 0u) {
        // PS1 Gouraud texture modulation: 128 = 1.0x neutral, 255 = ~2.0x overbright
        rgb = saturate(rgb * (i.col * (255.0 / 128.0)));
    }
    return float4(rgb, 1.0);
}

float4 PSMain_Normal(PSIn i) : SV_TARGET {
    if ((i.flags & 1u) == 0u) {
        return float4(i.col, 1.0);
    }
    uint texel = sample_psx_texel(i);
    if (texel == 0u) discard;
    return shade_texel(texel, i);
}

float4 PSMain_OpaqueNoStp(PSIn i) : SV_TARGET {
    uint texel = sample_psx_texel(i);
    if (texel == 0u || (texel & 0x8000u) != 0u) discard;
    return shade_texel(texel, i);
}

float4 PSMain_SemiStp(PSIn i) : SV_TARGET {
    uint texel = sample_psx_texel(i);
    if (texel == 0u || (texel & 0x8000u) == 0u) discard;
    return shade_texel(texel, i);
}

float4 PSMain_VramBlit(PSIn i) : SV_TARGET {
    uint vx = (uint(floor(i.uv.x))) & 1023u;
    uint vy = (uint(floor(i.uv.y))) & 511u;
    uint pix = vramTex.Load(int3(vx, vy, 0));
    return float4(rgb555_to_float3(pix), 1.0);
}
)HLSL";

} // namespace

struct RendererD3D11::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain> swapchain;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11Texture2D> scene_tex;
    ComPtr<ID3D11RenderTargetView> scene_rtv;

    // GPU-local DEFAULT usage VRAM texture (fast swizzled sampling, updated via UpdateSubresource).
    ComPtr<ID3D11Texture2D> vram_tex;
    ComPtr<ID3D11ShaderResourceView> vram_srv;

    ComPtr<ID3D11VertexShader> vs_hd;
    ComPtr<ID3D11VertexShader> vs_blit;
    ComPtr<ID3D11PixelShader> ps_normal;
    ComPtr<ID3D11PixelShader> ps_opaque_no_stp;
    ComPtr<ID3D11PixelShader> ps_semi_stp;
    ComPtr<ID3D11PixelShader> ps_vram_blit;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11Buffer> vb;
    u32 vb_capacity = 0;

    ComPtr<ID3D11RasterizerState> rs_scissor;
    ComPtr<ID3D11BlendState> blend_opaque;
    std::array<ComPtr<ID3D11BlendState>, 4> blend_abr;

    std::vector<D3D11Vertex> cpu_verts;
    std::vector<DrawBatch> batches;

    // Frame change tracking (avoids redundant 60 Hz HD renders on 30 FPS Spyro 3).
    u64 last_hd_version = ~0ULL;
    u64 last_sw_draws = ~0ULL;
    u64 last_sw_flips = ~0ULL;
    bool last_hd_mode = true;
    bool last_widescreen = false;
    float last_edge_mask = 0.0f;
    bool last_full_vram = false;
    bool scene_valid = false;
    bool force_present = true;
    // Prevents 1-frame black flash when toggling HD -> Classic SW before SW rasterizes its first frame.
    u64 sw_wait_flip = 0;
    bool sw_waiting_first_frame = false;

    float cb_last[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    std::string adapter_name;
    bool is_warp = false;
    u32 last_prims = 0;
    u32 last_batches = 0;
    bool ready = false;

    bool create_rtv() {
        rtv.Reset();
        scene_rtv.Reset();
        scene_tex.Reset();
        scene_valid = false;
        force_present = true;
        ComPtr<ID3D11Texture2D> bb;
        if (FAILED(swapchain->GetBuffer(0, IID_PPV_ARGS(&bb)))) return false;
        if (FAILED(device->CreateRenderTargetView(bb.Get(), nullptr, &rtv))) return false;

        D3D11_TEXTURE2D_DESC td{};
        bb->GetDesc(&td);
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.CPUAccessFlags = 0;
        td.MiscFlags = 0;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &scene_tex))) return false;
        if (FAILED(device->CreateRenderTargetView(scene_tex.Get(), nullptr, &scene_rtv))) return false;
        const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        ctx->ClearRenderTargetView(scene_rtv.Get(), black);
        return true;
    }

    bool create_headless_rtv(int w, int h) {
        rtv.Reset();
        scene_rtv.Reset();
        scene_tex.Reset();
        scene_valid = false;
        force_present = true;

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &scene_tex))) return false;
        if (FAILED(device->CreateRenderTargetView(scene_tex.Get(), nullptr, &scene_rtv))) return false;
        const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        ctx->ClearRenderTargetView(scene_rtv.Get(), black);
        return true;
    }

    bool init_pipeline() {
        auto compile_shader = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& out_blob) -> bool {
            ComPtr<ID3DBlob> err_blob;
            HRESULT chr = D3DCompile(kPsxShaderSource, std::strlen(kPsxShaderSource), "psx_hd.hlsl",
                                     nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                     &out_blob, &err_blob);
            if (FAILED(chr)) {
                if (err_blob) {
                    std::fprintf(stderr, "[D3D11 %s Error] %s\n", entry,
                        reinterpret_cast<const char*>(err_blob->GetBufferPointer()));
                }
                return false;
            }
            return true;
        };

        ComPtr<ID3DBlob> vs_hd_blob, vs_blit_blob, ps_norm_blob, ps_opq_blob, ps_semi_blob, ps_blit_blob;
        if (!compile_shader("VSMain_HD", "vs_4_0", vs_hd_blob)) return false;
        if (!compile_shader("VSMain_Blit", "vs_4_0", vs_blit_blob)) return false;
        if (!compile_shader("PSMain_Normal", "ps_4_0", ps_norm_blob)) return false;
        if (!compile_shader("PSMain_OpaqueNoStp", "ps_4_0", ps_opq_blob)) return false;
        if (!compile_shader("PSMain_SemiStp", "ps_4_0", ps_semi_blob)) return false;
        if (!compile_shader("PSMain_VramBlit", "ps_4_0", ps_blit_blob)) return false;

        if (FAILED(device->CreateVertexShader(vs_hd_blob->GetBufferPointer(), vs_hd_blob->GetBufferSize(), nullptr, &vs_hd))) return false;
        if (FAILED(device->CreateVertexShader(vs_blit_blob->GetBufferPointer(), vs_blit_blob->GetBufferSize(), nullptr, &vs_blit))) return false;
        if (FAILED(device->CreatePixelShader(ps_norm_blob->GetBufferPointer(), ps_norm_blob->GetBufferSize(), nullptr, &ps_normal))) return false;
        if (FAILED(device->CreatePixelShader(ps_opq_blob->GetBufferPointer(), ps_opq_blob->GetBufferSize(), nullptr, &ps_opaque_no_stp))) return false;
        if (FAILED(device->CreatePixelShader(ps_semi_blob->GetBufferPointer(), ps_semi_blob->GetBufferSize(), nullptr, &ps_semi_stp))) return false;
        if (FAILED(device->CreatePixelShader(ps_blit_blob->GetBufferPointer(), ps_blit_blob->GetBufferSize(), nullptr, &ps_vram_blit))) return false;

        const D3D11_INPUT_ELEMENT_DESC ied[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,    0, offsetof(D3D11Vertex, pos),        D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(D3D11Vertex, col),        D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, offsetof(D3D11Vertex, uv),         D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32_UINT,        0, offsetof(D3D11Vertex, clut_tpage), D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32_UINT,        0, offsetof(D3D11Vertex, flags),      D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 3, DXGI_FORMAT_R32_UINT,        0, offsetof(D3D11Vertex, tex_win),    D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(D3D11Vertex, uv_lim),  D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(device->CreateInputLayout(ied, 7, vs_hd_blob->GetBufferPointer(), vs_hd_blob->GetBufferSize(), &layout))) return false;

        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = sizeof(FrameCB);
        cbd.Usage = D3D11_USAGE_DEFAULT;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(device->CreateBuffer(&cbd, nullptr, &cb))) return false;

        D3D11_TEXTURE2D_DESC td{};
        td.Width = Gpu::kVramWidth;
        td.Height = Gpu::kVramHeight;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16_UINT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &vram_tex))) return false;
        if (FAILED(device->CreateShaderResourceView(vram_tex.Get(), nullptr, &vram_srv))) return false;

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.ScissorEnable = TRUE;
        rd.DepthClipEnable = FALSE;
        if (FAILED(device->CreateRasterizerState(&rd, &rs_scissor))) return false;

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        bd.RenderTarget[0].BlendEnable = FALSE;
        if (FAILED(device->CreateBlendState(&bd, &blend_opaque))) return false;

        for (int abr = 0; abr < 4; ++abr) {
            D3D11_BLEND_DESC abd{};
            auto& rt = abd.RenderTarget[0];
            rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            rt.BlendEnable = TRUE;
            rt.SrcBlendAlpha = D3D11_BLEND_ONE;
            rt.DestBlendAlpha = D3D11_BLEND_ZERO;
            rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            switch (abr) {
                case 0:
                    rt.SrcBlend = D3D11_BLEND_BLEND_FACTOR;
                    rt.DestBlend = D3D11_BLEND_BLEND_FACTOR;
                    rt.BlendOp = D3D11_BLEND_OP_ADD;
                    break;
                case 1:
                    rt.SrcBlend = D3D11_BLEND_ONE;
                    rt.DestBlend = D3D11_BLEND_ONE;
                    rt.BlendOp = D3D11_BLEND_OP_ADD;
                    break;
                case 2:
                    rt.SrcBlend = D3D11_BLEND_ONE;
                    rt.DestBlend = D3D11_BLEND_ONE;
                    rt.BlendOp = D3D11_BLEND_OP_REV_SUBTRACT;
                    break;
                case 3:
                    rt.SrcBlend = D3D11_BLEND_BLEND_FACTOR;
                    rt.DestBlend = D3D11_BLEND_ONE;
                    rt.BlendOp = D3D11_BLEND_OP_ADD;
                    break;
            }
            if (FAILED(device->CreateBlendState(&abd, &blend_abr[abr]))) return false;
        }

        if (!ensure_vb(65536u)) return false;
        ready = true;
        return true;
    }

    bool ensure_vb(u32 needed_verts) {
        if (needed_verts <= vb_capacity && vb) return true;
        u32 cap = std::max<u32>(65536u, vb_capacity * 2u);
        while (cap < needed_verts) cap *= 2u;

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = cap * static_cast<u32>(sizeof(D3D11Vertex));
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        ComPtr<ID3D11Buffer> new_vb;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &new_vb))) return false;
        vb = new_vb;
        vb_capacity = cap;
        return true;
    }

    void update_cb(float dx, float dy, float dw, float dh) {
        if (dx == cb_last[0] && dy == cb_last[1] && dw == cb_last[2] && dh == cb_last[3]) {
            return;
        }
        cb_last[0] = dx; cb_last[1] = dy; cb_last[2] = dw; cb_last[3] = dh;
        FrameCB fcb{{dx, dy, dw, dh}};
        ctx->UpdateSubresource(cb.Get(), 0, nullptr, &fcb, 0, 0);
    }

    void upload_vram(const Gpu& gpu) {
        ctx->UpdateSubresource(
            vram_tex.Get(), 0, nullptr,
            gpu.vram(),
            static_cast<UINT>(Gpu::kVramWidth * sizeof(u16)),
            0);
    }

    void set_blend(bool semi, u8 abr, int& cached_blend) {
        const int key = semi ? (1 + static_cast<int>(abr & 3u)) : 0;
        if (key == cached_blend) return;
        cached_blend = key;
        if (!semi) {
            ctx->OMSetBlendState(blend_opaque.Get(), nullptr, 0xFFFFFFFFu);
            return;
        }
        const float f50[4] = {0.5f, 0.5f, 0.5f, 0.5f};
        const float f25[4] = {0.25f, 0.25f, 0.25f, 0.25f};
        const float* fac = (abr == 0) ? f50 : ((abr == 3) ? f25 : nullptr);
        ctx->OMSetBlendState(blend_abr[abr & 3u].Get(), fac, 0xFFFFFFFFu);
    }
};

RendererD3D11::RendererD3D11()
    : impl_(std::make_unique<Impl>()) {}

RendererD3D11::~RendererD3D11() {
    shutdown();
}

bool RendererD3D11::is_ready() const {
    return impl_ && impl_->ready;
}

bool RendererD3D11::is_warp() const {
    return impl_ && impl_->is_warp;
}

std::string RendererD3D11::adapter_name() const {
    return impl_ ? impl_->adapter_name : std::string();
}

u32 RendererD3D11::last_prim_count() const {
    return impl_ ? impl_->last_prims : 0u;
}

u32 RendererD3D11::last_batch_count() const {
    return impl_ ? impl_->last_batches : 0u;
}

bool RendererD3D11::init(void* raw_hwnd, int width, int height) {
    if (!raw_hwnd || width <= 0 || height <= 0) return false;
    shutdown();

    width_ = width;
    height_ = height;

    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferCount = 2;
    scd.BufferDesc.Width = static_cast<UINT>(width);
    scd.BufferDesc.Height = static_cast<UINT>(height);
    scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = reinterpret_cast<HWND>(raw_hwnd);
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;
    // Prefer modern Windows 10/11 low-latency flip model; fall back to DISCARD if unavailable.
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    D3D_FEATURE_LEVEL fl_out{};
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};

    // Pick the hardware GPU with the largest dedicated VRAM (prefers discrete NVIDIA/AMD over integrated Intel).
    ComPtr<IDXGIAdapter1> best_adapter;
    {
        ComPtr<IDXGIFactory1> dxgi_factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&dxgi_factory)))) {
            SIZE_T best_vram = 0;
            for (UINT i = 0; ; ++i) {
                ComPtr<IDXGIAdapter1> cand;
                if (dxgi_factory->EnumAdapters1(i, &cand) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(cand->GetDesc1(&desc))) {
                    if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
                    if (!best_adapter || desc.DedicatedVideoMemory > best_vram) {
                        best_adapter = cand;
                        best_vram = desc.DedicatedVideoMemory;
                    }
                }
            }
        }
    }

    auto try_create = [&](IDXGIAdapter* adapter, D3D_DRIVER_TYPE drv, DXGI_SWAP_EFFECT effect) -> HRESULT {
        scd.SwapEffect = effect;
        return D3D11CreateDeviceAndSwapChain(
            adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : drv, nullptr, 0,
            levels, 2, D3D11_SDK_VERSION,
            &scd, &impl_->swapchain, &impl_->device, &fl_out, &impl_->ctx);
    };

    impl_->is_warp = false;
    HRESULT hr = E_FAIL;
    if (best_adapter) {
        hr = try_create(best_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, DXGI_SWAP_EFFECT_FLIP_DISCARD);
        if (FAILED(hr)) hr = try_create(best_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, DXGI_SWAP_EFFECT_DISCARD);
    }
    if (FAILED(hr)) hr = try_create(nullptr, D3D_DRIVER_TYPE_HARDWARE, DXGI_SWAP_EFFECT_FLIP_DISCARD);
    if (FAILED(hr)) hr = try_create(nullptr, D3D_DRIVER_TYPE_HARDWARE, DXGI_SWAP_EFFECT_DISCARD);
    if (FAILED(hr)) {
        impl_->is_warp = true;
        hr = try_create(nullptr, D3D_DRIVER_TYPE_WARP, DXGI_SWAP_EFFECT_FLIP_DISCARD);
        if (FAILED(hr)) hr = try_create(nullptr, D3D_DRIVER_TYPE_WARP, DXGI_SWAP_EFFECT_DISCARD);
        if (FAILED(hr)) return false;
    }

    // Query GPU adapter name & cap queued GPU frame latency to 1 (prevents sluggish input lag!).
    impl_->adapter_name = impl_->is_warp ? "WARP Software" : "Hardware GPU";
    ComPtr<IDXGIDevice1> dxgi_dev;
    if (SUCCEEDED(impl_->device.As(&dxgi_dev))) {
        dxgi_dev->SetMaximumFrameLatency(1);
        ComPtr<IDXGIAdapter> adapter;
        if (SUCCEEDED(dxgi_dev->GetAdapter(&adapter))) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                char buf[256]{};
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, buf, sizeof(buf) - 1, nullptr, nullptr);
                if (buf[0] != '\0') impl_->adapter_name = buf;
            }
        }
    }

    // Disable DXGI's own Alt+Enter interception so our Win32Window handles borderless fullscreen cleanly.
    ComPtr<IDXGIFactory> factory;
    if (SUCCEEDED(impl_->swapchain->GetParent(IID_PPV_ARGS(&factory)))) {
        factory->MakeWindowAssociation(reinterpret_cast<HWND>(raw_hwnd), DXGI_MWA_NO_ALT_ENTER);
    }

    if (!impl_->create_rtv()) return false;
    const auto t_pipe = std::chrono::steady_clock::now();
    const bool pipe_ok = impl_->init_pipeline();
    shader_compile_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_pipe).count();
    return pipe_ok;
}

bool RendererD3D11::init_headless(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    shutdown();

    width_ = width;
    height_ = height;

    D3D_FEATURE_LEVEL fl_out{};
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};

    ComPtr<IDXGIAdapter1> best_adapter;
    {
        ComPtr<IDXGIFactory1> dxgi_factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&dxgi_factory)))) {
            SIZE_T best_vram = 0;
            for (UINT i = 0; ; ++i) {
                ComPtr<IDXGIAdapter1> cand;
                if (dxgi_factory->EnumAdapters1(i, &cand) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(cand->GetDesc1(&desc))) {
                    if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
                    if (!best_adapter || desc.DedicatedVideoMemory > best_vram) {
                        best_adapter = cand;
                        best_vram = desc.DedicatedVideoMemory;
                    }
                }
            }
        }
    }

    impl_->is_warp = false;
    HRESULT hr = E_FAIL;
    if (best_adapter) {
        hr = D3D11CreateDevice(best_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                               levels, 2, D3D11_SDK_VERSION, &impl_->device, &fl_out, &impl_->ctx);
    }
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                               levels, 2, D3D11_SDK_VERSION, &impl_->device, &fl_out, &impl_->ctx);
    }
    if (FAILED(hr)) {
        impl_->is_warp = true;
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                               levels, 2, D3D11_SDK_VERSION, &impl_->device, &fl_out, &impl_->ctx);
        if (FAILED(hr)) return false;
    }

    impl_->adapter_name = impl_->is_warp ? "WARP Software (Headless)" : "Hardware GPU (Headless)";
    ComPtr<IDXGIDevice1> dxgi_dev;
    if (SUCCEEDED(impl_->device.As(&dxgi_dev))) {
        ComPtr<IDXGIAdapter> adapter;
        if (SUCCEEDED(dxgi_dev->GetAdapter(&adapter))) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                char buf[256]{};
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, buf, sizeof(buf) - 1, nullptr, nullptr);
                if (buf[0] != '\0') impl_->adapter_name = std::string(buf) + " (Headless)";
            }
        }
    }

    if (!impl_->create_headless_rtv(width, height)) return false;
    const auto t_pipe = std::chrono::steady_clock::now();
    const bool pipe_ok = impl_->init_pipeline();
    shader_compile_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_pipe).count();
    return pipe_ok;
}

void RendererD3D11::shutdown() {
    if (!impl_) return;
    impl_->ready = false;
    impl_->scene_rtv.Reset();
    impl_->scene_tex.Reset();
    impl_->rtv.Reset();
    impl_->vram_srv.Reset();
    impl_->vram_tex.Reset();
    impl_->vb.Reset();
    impl_->cb.Reset();
    impl_->layout.Reset();
    impl_->ps_vram_blit.Reset();
    impl_->ps_semi_stp.Reset();
    impl_->ps_opaque_no_stp.Reset();
    impl_->ps_normal.Reset();
    impl_->vs_blit.Reset();
    impl_->vs_hd.Reset();
    impl_->rs_scissor.Reset();
    impl_->blend_opaque.Reset();
    for (auto& b : impl_->blend_abr) b.Reset();
    impl_->swapchain.Reset();
    impl_->ctx.Reset();
    impl_->device.Reset();
    impl_->vb_capacity = 0;
}

void RendererD3D11::resize(int width, int height) {
    if (!impl_ || !impl_->ready || width <= 0 || height <= 0) return;
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;

    impl_->ctx->OMSetRenderTargets(0, nullptr, nullptr);
    impl_->rtv.Reset();
    if (SUCCEEDED(impl_->swapchain->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0))) {
        impl_->create_rtv();
    }
}

void RendererD3D11::render(Gpu& gpu, bool hd_mode, bool widescreen_16_9, bool show_full_vram,
                           const std::filesystem::path* save_bmp_path) {
    if (!impl_ || !impl_->ready || !impl_->scene_rtv || width_ <= 0 || height_ <= 0) return;

    const bool want_snap = (save_bmp_path && !save_bmp_path->empty());
    const bool mode_changed = (hd_mode != impl_->last_hd_mode) ||
                              (widescreen_16_9 != impl_->last_widescreen) ||
                              (edge_mask_frac_ != impl_->last_edge_mask) ||
                              (show_full_vram != impl_->last_full_vram);

    // If user just toggled from HD -> Classic SW, hold the last HD frame for 1 flip so the
    // software rasterizer finishes drawing one full frame into VRAM (eliminates 1-frame black flash!).
    if (impl_->last_hd_mode && !hd_mode && !show_full_vram && impl_->scene_valid) {
        impl_->sw_waiting_first_frame = true;
        impl_->sw_wait_flip = gpu.display_flips();
        gpu.mark_vram_dirty();
    }
    if (hd_mode || show_full_vram) {
        impl_->sw_waiting_first_frame = false;
    }
    if (impl_->sw_waiting_first_frame) {
        if (gpu.display_flips() >= impl_->sw_wait_flip + 2u) {
            impl_->sw_waiting_first_frame = false;
            impl_->force_present = true;
        } else {
            impl_->last_hd_mode = hd_mode;
            impl_->last_widescreen = widescreen_16_9;
            impl_->last_edge_mask = edge_mask_frac_;
            impl_->last_full_vram = show_full_vram;
            return; // Keep previous frame on screen cleanly while SW warms up 1 frame
        }
    }

    impl_->last_hd_mode = hd_mode;
    impl_->last_widescreen = widescreen_16_9;
    impl_->last_edge_mask = edge_mask_frac_;
    impl_->last_full_vram = show_full_vram;

    ID3D11DeviceContext* ctx = impl_->ctx.Get();

    // Compute centered aspect-ratio viewport (2:1 VRAM, 16:9 Widescreen, or 4:3 Classic).
    const double target_aspect = show_full_vram ? 2.0 : (widescreen_16_9 ? (16.0 / 9.0) : (4.0 / 3.0));
    int view_w = width_;
    int view_h = height_;
    int view_x = 0;
    int view_y = 0;
    if (static_cast<double>(width_) / static_cast<double>(height_) > target_aspect) {
        view_w = static_cast<int>(height_ * target_aspect + 0.5);
        view_x = (width_ - view_w) / 2;
    } else {
        view_h = static_cast<int>(width_ / target_aspect + 0.5);
        view_y = (height_ - view_h) / 2;
    }

    // Horizontal picture limits inside the viewport (edge mask on full-screen 2D screens).
    const int mask_px = show_full_vram ? 0 : static_cast<int>(std::lround(view_w * edge_mask_frac_));
    const int pic_l = view_x + mask_px;
    const int pic_r = view_x + view_w - mask_px;

    D3D11_VIEWPORT vp{};
    vp.TopLeftX = static_cast<float>(view_x);
    vp.TopLeftY = static_cast<float>(view_y);
    vp.Width = static_cast<float>(view_w);
    vp.Height = static_cast<float>(view_h);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;

    // Classic software mode or Full VRAM view: only upload & present when VRAM/display changed!
    if (!hd_mode || show_full_vram) {
        const u64 cur_draws = gpu.draw_calls();
        const u64 cur_flips = gpu.display_flips();
        const bool dirty = gpu.consume_vram_dirty();
        const bool sw_changed = impl_->force_present || mode_changed || want_snap || dirty ||
                                (cur_draws != impl_->last_sw_draws) || (cur_flips != impl_->last_sw_flips);
        if (!sw_changed) return;

        impl_->force_present = false;
        impl_->last_sw_draws = cur_draws;
        impl_->last_sw_flips = cur_flips;
        impl_->upload_vram(gpu);

        ID3D11RenderTargetView* rtv = impl_->rtv.Get();
        const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->ClearRenderTargetView(rtv, black);
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(impl_->rs_scissor.Get());
        ctx->IASetInputLayout(impl_->layout.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(impl_->vs_blit.Get(), nullptr, 0);
        ctx->PSSetShader(impl_->ps_vram_blit.Get(), nullptr, 0);
        ID3D11ShaderResourceView* srvs[1] = {impl_->vram_srv.Get()};
        ctx->PSSetShaderResources(0, 1, srvs);

        const float u0 = show_full_vram ? 0.0f : static_cast<float>(gpu.display_x());
        const float v0 = show_full_vram ? 0.0f : static_cast<float>(gpu.display_y());
        const float u1 = u0 + static_cast<float>(show_full_vram ? Gpu::kVramWidth : gpu.display_width());
        const float v1 = v0 + static_cast<float>(show_full_vram ? Gpu::kVramHeight : gpu.display_height());

        const D3D11Vertex quad[6] = {
            {{-1.0f,  1.0f}, {1,1,1}, {u0, v0}, 0, 0, 0},
            {{ 1.0f,  1.0f}, {1,1,1}, {u1, v0}, 0, 0, 0},
            {{-1.0f, -1.0f}, {1,1,1}, {u0, v1}, 0, 0, 0},
            {{ 1.0f,  1.0f}, {1,1,1}, {u1, v0}, 0, 0, 0},
            {{ 1.0f, -1.0f}, {1,1,1}, {u1, v1}, 0, 0, 0},
            {{-1.0f, -1.0f}, {1,1,1}, {u0, v1}, 0, 0, 0},
        };

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(impl_->vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, quad, sizeof(quad));
            ctx->Unmap(impl_->vb.Get(), 0);
        }

        const UINT stride = sizeof(D3D11Vertex);
        const UINT offset = 0;
        ID3D11Buffer* vbs[1] = {impl_->vb.Get()};
        ctx->IASetVertexBuffers(0, 1, vbs, &stride, &offset);
        // Only the part of the display area inside the GP1(06h)/GP1(07h) range reaches the TV.
        int crop_r = pic_r;
        int crop_b = view_y + view_h;
        if (!show_full_vram && gpu.display_width() > 0 && gpu.display_height() > 0) {
            crop_r = std::min(pic_r, view_x + static_cast<int>(std::lround(
                view_w * static_cast<double>(gpu.visible_width()) / static_cast<double>(gpu.display_width()))));
            crop_b = view_y + static_cast<int>(std::lround(
                view_h * static_cast<double>(gpu.visible_height()) / static_cast<double>(gpu.display_height())));
        }
        D3D11_RECT sc{pic_l, view_y, crop_r, crop_b};
        ctx->RSSetScissorRects(1, &sc);
        int cached_blend = -1;
        impl_->set_blend(false, 0, cached_blend);
        ctx->Draw(6, 0);

        if (want_snap) {
            save_backbuffer_bmp(*save_bmp_path);
        }
        impl_->swapchain->Present(0, 0);
        return;
    }

    // Hardware HD Mode: upload VRAM texture ONLY when textures/CLUTs were actually modified
    // (or always upload right before an offscreen headless capture so textures are guaranteed fresh).
    if (gpu.consume_vram_dirty() || (!impl_->swapchain && want_snap)) {
        impl_->upload_vram(gpu);
    }

    // Render & present ONLY when a new HD frame was actually flipped (exact 30 Hz on Spyro 3),
    // or on mode/aspect/resize/screenshot — eliminates redundant 60 Hz double-rendering!
    const u64 cur_ver = gpu.hd_version();
    const bool frame_changed = !impl_->scene_valid || mode_changed || (!impl_->swapchain && want_snap) || (cur_ver != impl_->last_hd_version);
    if (!frame_changed && !impl_->force_present && !want_snap) {
        return;
    }

    const auto& prims = gpu.hd_prims();
    if (frame_changed && !prims.empty()) {
        impl_->last_hd_version = cur_ver;
        impl_->scene_valid = true;

        const float dx = static_cast<float>(gpu.hd_disp_x());
        const float dy = static_cast<float>(gpu.hd_disp_y());
        const float dw = static_cast<float>(std::max<u32>(1u, gpu.hd_disp_w()));
        const float dh = static_cast<float>(std::max<u32>(1u, gpu.hd_disp_h()));
        const double sx_scale = static_cast<double>(view_w) / static_cast<double>(dw);
        const double sy_scale = static_cast<double>(view_h) / static_cast<double>(dh);

        impl_->cpu_verts.clear();
        impl_->batches.clear();
        impl_->cpu_verts.reserve(prims.size() * 3u);

        u32 visible_prims = 0;
        bool has_direct_vram = false;
        for (const auto& p : prims) {
            const int sc_l = std::clamp(view_x + static_cast<int>(std::floor((p.clip_x1 - dx) * sx_scale)), pic_l, pic_r);
            const int sc_t = std::clamp(view_y + static_cast<int>(std::floor((p.clip_y1 - dy) * sy_scale)), view_y, view_y + view_h);
            const int sc_r = std::clamp(view_x + static_cast<int>(std::ceil((p.clip_x2 + 1 - dx) * sx_scale)), pic_l, pic_r);
            const int sc_b = std::clamp(view_y + static_cast<int>(std::ceil((p.clip_y2 + 1 - dy) * sy_scale)), view_y, view_y + view_h);
            if (sc_r <= sc_l || sc_b <= sc_t) continue;
            ++visible_prims;
            if (p.direct_vram) has_direct_vram = true;

            const u8 abr = static_cast<u8>((p.tpage >> 5u) & 3u);
            const u32 start = static_cast<u32>(impl_->cpu_verts.size());

            const u32 ct = static_cast<u32>(p.clut) | (static_cast<u32>(p.tpage) << 16u);
            const u32 fl = (p.textured ? 1u : 0u) | (p.raw_tex ? 2u : 0u) | ((p.textured && p.uv_limited) ? 4u : 0u);
            for (int k = 0; k < 3; ++k) {
                D3D11Vertex v{};
                v.pos[0] = p.x[k];
                v.pos[1] = p.y[k];
                const u32 c = p.col[k];
                v.col[0] = static_cast<float>(c & 0xFFu) * (1.0f / 255.0f);
                v.col[1] = static_cast<float>((c >> 8u) & 0xFFu) * (1.0f / 255.0f);
                v.col[2] = static_cast<float>((c >> 16u) & 0xFFu) * (1.0f / 255.0f);
                v.uv[0] = p.u[k];
                v.uv[1] = p.v[k];
                v.clut_tpage = ct;
                v.flags = fl;
                v.tex_win = p.tex_win;
                v.uv_lim[0] = p.uv_lim[0]; v.uv_lim[1] = p.uv_lim[1];
                v.uv_lim[2] = p.uv_lim[2]; v.uv_lim[3] = p.uv_lim[3];
                impl_->cpu_verts.push_back(v);
            }

            // Merge ALL consecutive opaque primitives (textured & untextured share PSMain_Normal!),
            // only splitting on clip rect, direct VRAM image blit, or semi-transparency mode change!
            if (!impl_->batches.empty()) {
                auto& back = impl_->batches.back();
                if (back.clip_x1 == p.clip_x1 && back.clip_y1 == p.clip_y1 &&
                    back.clip_x2 == p.clip_x2 && back.clip_y2 == p.clip_y2 &&
                    back.direct_vram == p.direct_vram &&
                    back.semi_transp == p.semi_transp &&
                    (!p.semi_transp || (back.textured == p.textured && back.abr == abr))) {
                    back.vtx_count += 3u;
                    continue;
                }
            }
            impl_->batches.push_back(DrawBatch{start, 3u, p.clip_x1, p.clip_y1, p.clip_x2, p.clip_y2, p.semi_transp, p.textured, p.direct_vram, abr});
        }

        impl_->last_prims = visible_prims;
        impl_->last_batches = static_cast<u32>(impl_->batches.size());

        // Only clear & redraw persistent HD scene if this frame contains visible on-screen primitives.
        if (visible_prims > 0u && !impl_->cpu_verts.empty() && impl_->ensure_vb(static_cast<u32>(impl_->cpu_verts.size()))) {
            ID3D11RenderTargetView* srtv = impl_->scene_rtv.Get();
            const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            ctx->OMSetRenderTargets(1, &srtv, nullptr);
            if (visible_prims >= 32u || has_direct_vram || mode_changed) {
                ctx->ClearRenderTargetView(srtv, black);
            }

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(ctx->Map(impl_->vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, impl_->cpu_verts.data(), impl_->cpu_verts.size() * sizeof(D3D11Vertex));
                ctx->Unmap(impl_->vb.Get(), 0);
            }

            ctx->RSSetViewports(1, &vp);
            ctx->RSSetState(impl_->rs_scissor.Get());
            ctx->IASetInputLayout(impl_->layout.Get());
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(impl_->vs_hd.Get(), nullptr, 0);
            impl_->update_cb(dx, dy, dw, dh);
            ID3D11Buffer* cbs[1] = {impl_->cb.Get()};
            ctx->VSSetConstantBuffers(0, 1, cbs);
            ID3D11ShaderResourceView* srvs[1] = {impl_->vram_srv.Get()};
            ctx->PSSetShaderResources(0, 1, srvs);

            const UINT stride = sizeof(D3D11Vertex);
            const UINT offset = 0;
            ID3D11Buffer* vbs[1] = {impl_->vb.Get()};
            ctx->IASetVertexBuffers(0, 1, vbs, &stride, &offset);

            ID3D11PixelShader* cur_ps = nullptr;
            int cached_blend = -1;
            D3D11_RECT last_sc{-1, -1, -1, -1};
            auto set_ps = [&](ID3D11PixelShader* ps) {
                if (ps != cur_ps) {
                    cur_ps = ps;
                    ctx->PSSetShader(ps, nullptr, 0);
                }
            };

            for (const auto& b : impl_->batches) {
                const int sc_l = std::clamp(view_x + static_cast<int>(std::floor((b.clip_x1 - dx) * sx_scale)), pic_l, pic_r);
                const int sc_t = std::clamp(view_y + static_cast<int>(std::floor((b.clip_y1 - dy) * sy_scale)), view_y, view_y + view_h);
                const int sc_r = std::clamp(view_x + static_cast<int>(std::ceil((b.clip_x2 + 1 - dx) * sx_scale)), pic_l, pic_r);
                const int sc_b = std::clamp(view_y + static_cast<int>(std::ceil((b.clip_y2 + 1 - dy) * sy_scale)), view_y, view_y + view_h);
                if (sc_r <= sc_l || sc_b <= sc_t) continue;

                if (sc_l != last_sc.left || sc_t != last_sc.top || sc_r != last_sc.right || sc_b != last_sc.bottom) {
                    last_sc = D3D11_RECT{sc_l, sc_t, sc_r, sc_b};
                    ctx->RSSetScissorRects(1, &last_sc);
                }

                if (b.direct_vram) {
                    // Direct CPU->VRAM display image (Sony/Universal/Insomniac boot logos, splash screens, FMV).
                    set_ps(impl_->ps_vram_blit.Get());
                    impl_->set_blend(false, 0, cached_blend);
                    ctx->Draw(b.vtx_count, b.start_vtx);
                } else if (!b.semi_transp) {
                    set_ps(impl_->ps_normal.Get());
                    impl_->set_blend(false, 0, cached_blend);
                    ctx->Draw(b.vtx_count, b.start_vtx);
                } else if (!b.textured) {
                    set_ps(impl_->ps_normal.Get());
                    impl_->set_blend(true, b.abr, cached_blend);
                    ctx->Draw(b.vtx_count, b.start_vtx);
                } else {
                    // Two-pass PS1 textured semi-transparency using dedicated zero-branch pixel shaders!
                    set_ps(impl_->ps_opaque_no_stp.Get());
                    impl_->set_blend(false, 0, cached_blend);
                    ctx->Draw(b.vtx_count, b.start_vtx);

                    set_ps(impl_->ps_semi_stp.Get());
                    impl_->set_blend(true, b.abr, cached_blend);
                    ctx->Draw(b.vtx_count, b.start_vtx);
                }
            }
        }
    }

    impl_->force_present = false;

    if (impl_->swapchain) {
        // Copy persistent HD scene texture straight to the swapchain backbuffer (instant GPU copy!).
        ComPtr<ID3D11Texture2D> bb;
        if (SUCCEEDED(impl_->swapchain->GetBuffer(0, IID_PPV_ARGS(&bb)))) {
            ctx->CopyResource(bb.Get(), impl_->scene_tex.Get());
        }
        if (want_snap) {
            save_backbuffer_bmp(*save_bmp_path);
        }
        impl_->swapchain->Present(0, 0);
    } else if (want_snap) {
        save_backbuffer_bmp(*save_bmp_path);
    }
}

bool RendererD3D11::save_backbuffer_bmp(const std::filesystem::path& path) {
    if (!impl_ || !impl_->ready) return false;
    ComPtr<ID3D11Texture2D> src_tex;
    if (impl_->swapchain) {
        if (FAILED(impl_->swapchain->GetBuffer(0, IID_PPV_ARGS(&src_tex)))) return false;
    } else if (impl_->scene_tex) {
        src_tex = impl_->scene_tex;
    } else {
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    src_tex->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(impl_->device->CreateTexture2D(&desc, nullptr, &staging))) return false;
    impl_->ctx->CopyResource(staging.Get(), src_tex.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(impl_->ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        impl_->ctx->Unmap(staging.Get(), 0);
        return false;
    }

    const u32 w = desc.Width;
    const u32 h = desc.Height;
    const u32 row_bytes = (w * 3u + 3u) & ~3u;
    const u32 pixel_bytes = row_bytes * h;
    u8 hdr[54]{};
    hdr[0] = 'B'; hdr[1] = 'M';
    write_le32(&hdr[2], 54u + pixel_bytes);
    write_le32(&hdr[10], 54u);
    write_le32(&hdr[14], 40u);
    write_le32(&hdr[18], w);
    write_le32(&hdr[22], h);
    write_le16(&hdr[26], 1u);
    write_le16(&hdr[28], 24u);
    write_le32(&hdr[34], pixel_bytes);
    f.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));

    std::vector<u8> row(row_bytes, 0);
    const u8* src_base = reinterpret_cast<const u8*>(mapped.pData);
    for (s32 y = static_cast<s32>(h) - 1; y >= 0; --y) {
        const u8* sp = src_base + static_cast<std::size_t>(y) * mapped.RowPitch;
        for (u32 x = 0; x < w; ++x) {
            row[x * 3 + 0] = sp[x * 4 + 2]; // B
            row[x * 3 + 1] = sp[x * 4 + 1]; // G
            row[x * 3 + 2] = sp[x * 4 + 0]; // R
        }
        f.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    impl_->ctx->Unmap(staging.Get(), 0);
    return f.good();
}

} // namespace spyro3::runtime

#else
namespace spyro3::runtime {
struct RendererD3D11::Impl {};
RendererD3D11::RendererD3D11() = default;
RendererD3D11::~RendererD3D11() = default;
bool RendererD3D11::init(void*, int, int) { return false; }
bool RendererD3D11::init_headless(int, int) { return false; }
void RendererD3D11::shutdown() {}
void RendererD3D11::resize(int, int) {}
void RendererD3D11::render(Gpu&, bool, bool, bool, const std::filesystem::path*) {}
bool RendererD3D11::save_backbuffer_bmp(const std::filesystem::path&) { return false; }
bool RendererD3D11::is_ready() const { return false; }
bool RendererD3D11::is_warp() const { return false; }
std::string RendererD3D11::adapter_name() const { return {}; }
u32 RendererD3D11::last_prim_count() const { return 0; }
u32 RendererD3D11::last_batch_count() const { return 0; }
} // namespace spyro3::runtime
#endif
