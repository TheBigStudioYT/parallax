#include "scene.h"

#include <d3dcompiler.h>
#include <wincodec.h>
#include <cmath>
#include <cstring>

#include "resource_ids.h"

namespace {

template <class T> void safeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// The shaders: output the baked texture, plus the baked light shafts. The shafts were
// rendered from a fixed camera, so each surface looks them up by projecting itself
// into that camera; that keeps them in place while the view drifts.
const char kShader[] = R"(
cbuffer Constants : register(b0) {
    row_major float4x4 viewProj;
    row_major float4x4 volumeViewProj;
};
struct VSIn  { float3 pos : POSITION; float2 uv : TEXCOORD0; };
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; float4 vol : TEXCOORD1; };
VSOut vs_main(VSIn i) {
    VSOut o;
    o.pos = mul(float4(i.pos, 1.0), viewProj);
    o.vol = mul(float4(i.pos, 1.0), volumeViewProj);
    o.uv = i.uv;
    return o;
}
Texture2D baked : register(t0);
Texture2D shafts : register(t1);
SamplerState smp : register(s0);
float4 ps_main(VSOut i) : SV_Target {
    float3 c = baked.Sample(smp, i.uv).rgb;
    float2 v = i.vol.xy / i.vol.w;
    float2 uv = float2(v.x * 0.5 + 0.5, 0.5 - v.y * 0.5);
    if (i.vol.w > 0 && all(uv > 0) && all(uv < 1)) {
        float3 s = shafts.SampleLevel(smp, uv, 0).rgb;
        c = 1 - (1 - c) * (1 - s);  // screen blend
    }
    return float4(c, 1.0);
}
)";

struct Vec3 { float x, y, z; };
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 normalize(Vec3 a) { float l = std::sqrt(dot(a, a)); return scale(a, 1.0f / l); }

struct Mat4 { float m[4][4]; };

Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r = {};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}

// Left-handed, row-vector matrices (as in D3DX/DirectXMath).
Mat4 lookAt(Vec3 eye, Vec3 at, Vec3 up) {
    Vec3 z = normalize(sub(at, eye));
    Vec3 x = normalize(cross(up, z));
    Vec3 y = cross(z, x);
    return {{{x.x, y.x, z.x, 0}, {x.y, y.y, z.y, 0}, {x.z, y.z, z.z, 0},
             {-dot(x, eye), -dot(y, eye), -dot(z, eye), 1}}};
}

Mat4 perspective(float fovY, float aspect, float zn, float zf) {
    float h = 1.0f / std::tan(fovY / 2), w = h / aspect, q = zf / (zf - zn);
    return {{{w, 0, 0, 0}, {0, h, 0, 0}, {0, 0, q, 1}, {0, 0, -zn * q, 0}}};
}

bool resourceBytes(int id, const BYTE** data, DWORD* size) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!res) return false;
    HGLOBAL mem = LoadResource(nullptr, res);
    if (!mem) return false;
    *data = static_cast<const BYTE*>(LockResource(mem));
    *size = SizeofResource(nullptr, res);
    return *data && *size;
}

} // namespace

bool Scene::init(ID3D11Device* device) {
    release();
    const int ids[kTextures] = {IDR_ROOM_TEXTURE, IDR_OUTSIDE_TEXTURE, IDR_SEA_TEXTURE, IDR_SKY_TEXTURE};
    ready_ = loadMesh(device) && createShaders(device) &&
             loadTexture(device, IDR_VOLUME_TEXTURE, &volume_);
    for (int i = 0; ready_ && i < kTextures; ++i) ready_ = loadTexture(device, ids[i], &textures_[i]);
    if (!ready_) release();
    return ready_;
}

void Scene::release() {
    ready_ = false;
    meshes_.clear();
    safeRelease(vertices_);
    safeRelease(constants_);
    safeRelease(vs_);
    safeRelease(ps_);
    safeRelease(layout_);
    safeRelease(sampler_);
    safeRelease(raster_);
    safeRelease(depth_);
    for (auto*& t : textures_) safeRelease(t);
    safeRelease(volume_);
}

bool Scene::loadMesh(ID3D11Device* device) {
    const BYTE* p = nullptr;
    DWORD size = 0;
    if (!resourceBytes(IDR_ROOM_MESH, &p, &size)) return false;
    const BYTE* end = p + size;

    auto read = [&](void* dst, size_t n) {
        if (size_t(end - p) < n) return false;
        std::memcpy(dst, p, n);
        p += n;
        return true;
    };

    char magic[4];
    UINT version = 0, meshCount = 0;
    if (!read(magic, 4) || std::memcmp(magic, "PRLX", 4) != 0) return false;
    if (!read(&version, 4) || version != 2) return false;
    if (!read(camPos_, 12) || !read(camTarget_, 12) || !read(&fovY_, 4)) return false;
    if (!read(&volumeFovY_, 4) || !read(&volumeAspect_, 4)) return false;
    if (!read(&meshCount, 4) || meshCount > 16) return false;

    std::vector<float> all;
    for (UINT i = 0; i < meshCount; ++i) {
        UINT tex = 0, count = 0;
        if (!read(&tex, 4) || !read(&count, 4) || tex >= UINT(kTextures)) return false;
        size_t floats = size_t(count) * 5;
        size_t first = all.size() / 5;
        all.resize(all.size() + floats);
        if (!read(all.data() + first * 5, floats * sizeof(float))) return false;
        meshes_.push_back({tex, UINT(first), count});
    }
    if (all.empty()) return false;

    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = UINT(all.size() * sizeof(float));
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init = {all.data(), 0, 0};
    return SUCCEEDED(device->CreateBuffer(&bd, &init, &vertices_));
}

bool Scene::loadTexture(ID3D11Device* device, int resourceId, ID3D11ShaderResourceView** out) {
    const BYTE* data = nullptr;
    DWORD size = 0;
    if (!resourceBytes(resourceId, &data, &size)) return false;

    IWICImagingFactory* wic = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    ID3D11Texture2D* tex = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    bool ok = false;
    UINT w = 0, h = 0;
    std::vector<BYTE> pixels;

    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, reinterpret_cast<void**>(&wic)))) goto done;
    if (FAILED(wic->CreateStream(&stream))) goto done;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), size))) goto done;
    if (FAILED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) goto done;
    if (FAILED(decoder->GetFrame(0, &frame))) goto done;
    if (FAILED(wic->CreateFormatConverter(&converter))) goto done;
    if (FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom))) goto done;
    if (FAILED(converter->GetSize(&w, &h)) || !w || !h) goto done;
    pixels.resize(size_t(w) * h * 4);
    if (FAILED(converter->CopyPixels(nullptr, w * 4, UINT(pixels.size()), pixels.data()))) goto done;

    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 0;  // full mip chain
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &tex))) goto done;
        if (FAILED(device->CreateShaderResourceView(tex, nullptr, out))) goto done;
        device->GetImmediateContext(&ctx);
        ctx->UpdateSubresource(tex, 0, nullptr, pixels.data(), w * 4, 0);
        ctx->GenerateMips(*out);
        ok = true;
    }

done:
    safeRelease(ctx);
    safeRelease(tex);
    safeRelease(converter);
    safeRelease(frame);
    safeRelease(decoder);
    safeRelease(stream);
    safeRelease(wic);
    return ok;
}

bool Scene::createShaders(ID3D11Device* device) {
    // d3dcompiler_47.dll ships with Windows 10 and 11.
    HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!dll) return false;
    auto compile = reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(dll, "D3DCompile")));
    if (!compile) return false;

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    bool ok = SUCCEEDED(compile(kShader, sizeof(kShader) - 1, "scene", nullptr, nullptr, "vs_main",
                                "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsBlob, nullptr)) &&
              SUCCEEDED(compile(kShader, sizeof(kShader) - 1, "scene", nullptr, nullptr, "ps_main",
                                "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psBlob, nullptr)) &&
              SUCCEEDED(device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(),
                                                   nullptr, &vs_)) &&
              SUCCEEDED(device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(),
                                                  nullptr, &ps_));
    if (ok) {
        const D3D11_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        ok = SUCCEEDED(device->CreateInputLayout(layout, 2, vsBlob->GetBufferPointer(),
                                                 vsBlob->GetBufferSize(), &layout_));
    }
    safeRelease(vsBlob);
    safeRelease(psBlob);
    if (!ok) return false;

    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = 2 * sizeof(Mat4);
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&cb, nullptr, &constants_))) return false;

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = 8;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device->CreateSamplerState(&sd, &sampler_))) return false;

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    rd.MultisampleEnable = TRUE;
    if (FAILED(device->CreateRasterizerState(&rd, &raster_))) return false;

    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_LESS;
    return SUCCEEDED(device->CreateDepthStencilState(&dd, &depth_));
}

void Scene::draw(ID3D11DeviceContext* ctx, float aspect, float lookX, float lookY) {
    if (!ready_) return;

    // Parallax: slide the camera a little with the mouse while it keeps looking at the window.
    const Vec3 home = {camPos_[0], camPos_[1], camPos_[2]};
    const Vec3 at = {camTarget_[0], camTarget_[1], camTarget_[2]};
    const Vec3 up = {0, 1, 0};
    Vec3 fwd = normalize(sub(at, home));
    Vec3 right = normalize(cross(up, fwd));
    Vec3 eye = add(home, add(scale(right, lookX * 0.22f), scale(up, lookY * 0.10f)));

    const float pi = 3.14159265f, zn = 0.1f, zf = 6000.0f;
    Mat4 m[2] = {
        mul(lookAt(eye, at, up), perspective(fovY_ * pi / 180.0f, aspect, zn, zf)),
        mul(lookAt(home, at, up), perspective(volumeFovY_ * pi / 180.0f, volumeAspect_, zn, zf)),
    };
    ctx->UpdateSubresource(constants_, 0, nullptr, m, 0, 0);

    UINT stride = 5 * sizeof(float), offset = 0;
    ctx->IASetInputLayout(layout_);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetVertexBuffers(0, 1, &vertices_, &stride, &offset);
    ctx->VSSetShader(vs_, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &constants_);
    ctx->PSSetShader(ps_, nullptr, 0);
    ctx->PSSetSamplers(0, 1, &sampler_);
    ctx->PSSetShaderResources(1, 1, &volume_);
    ctx->RSSetState(raster_);
    ctx->OMSetDepthStencilState(depth_, 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

    for (const Mesh& m : meshes_) {
        ctx->PSSetShaderResources(0, 1, &textures_[m.texture]);
        ctx->Draw(m.vertexCount, m.firstVertex);
    }
}
