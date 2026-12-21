// The launcher's 3D background: a pre-baked sunset room by the sea.
// Lighting, shadows, AO, haze, the sea's reflections and the light shafts are all
// baked into textures by tools/bake_room.py, so drawing it is just textured
// triangles: no lights, no shading, no effects.
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <vector>

class Scene {
public:
    // Loads the mesh and textures embedded in the exe. Returns false if anything is missing.
    bool init(ID3D11Device* device);
    void release();
    bool ready() const { return ready_; }

    // look: -1..1 in x and y (mouse position), moves the camera slightly for a parallax effect.
    void draw(ID3D11DeviceContext* ctx, float aspect, float lookX, float lookY);

private:
    struct Mesh { UINT texture; UINT firstVertex; UINT vertexCount; };

    bool loadMesh(ID3D11Device* device);
    bool loadTexture(ID3D11Device* device, int resourceId, ID3D11ShaderResourceView** out);
    bool createShaders(ID3D11Device* device);

    bool ready_ = false;
    float camPos_[3] = {};
    float camTarget_[3] = {};
    float fovY_ = 50;
    float volumeFovY_ = 70;
    float volumeAspect_ = 2;
    std::vector<Mesh> meshes_;

    ID3D11Buffer* vertices_ = nullptr;
    ID3D11Buffer* constants_ = nullptr;
    ID3D11VertexShader* vs_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;
    ID3D11InputLayout* layout_ = nullptr;
    ID3D11SamplerState* sampler_ = nullptr;
    ID3D11RasterizerState* raster_ = nullptr;
    ID3D11DepthStencilState* depth_ = nullptr;
    static constexpr int kTextures = 4;
    ID3D11ShaderResourceView* textures_[kTextures] = {};
    ID3D11ShaderResourceView* volume_ = nullptr;
};
