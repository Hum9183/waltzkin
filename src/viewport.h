#pragma once
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "environment.h"

struct ViewportPixel {
    float red, green, blue, alpha;
};

class Viewport {
public:
    static constexpr unsigned viewConstantCount = 12;
    static constexpr unsigned sceneConstantCount = 40;
    struct EnvironmentTextures {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> sky, diffuse, specular, mips;
    };
    bool initialize(HWND window, const std::filesystem::path& shader);
    bool prepareEnvironment(const Environment& skybox, const std::filesystem::path& cache,
                            EnvironmentTextures& textures) const;
    void setEnvironment(const EnvironmentTextures& textures) { environmentTextures = textures; }
    bool draw(int width, int height, const float (&view)[viewConstantCount], const float (*scene)[4], bool raster,
              const ViewportPixel* pixels, int imageSize, bool upload,
              const std::filesystem::path* capture, bool& captured);

private:
    bool saveBackBuffer(const std::filesystem::path& path);
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext> context;
    Ptr<IDXGISwapChain1> swapchain;
    Ptr<ID3D11RenderTargetView> target;
    Ptr<ID3D11VertexShader> vertex;
    Ptr<ID3D11PixelShader> pixel;
    Ptr<ID3D11Buffer> constants;
    Ptr<ID3D11Buffer> sceneConstants, mesh;
    Ptr<ID3D11VertexShader> meshVertex;
    Ptr<ID3D11PixelShader> meshPixel;
    Ptr<ID3D11PixelShader> outlinePixel;
    Ptr<ID3D11InputLayout> meshLayout;
    Ptr<ID3D11RasterizerState> meshRasterizer;
    Ptr<ID3D11DepthStencilView> depth;
    UINT meshVertexCount = 0;
    Ptr<ID3D11SamplerState> sampler;
    EnvironmentTextures environmentTextures;
    Ptr<ID3D11ShaderResourceView> brdfLut;
    Ptr<ID3D11SamplerState> lutSampler;
    Ptr<ID3D11ShaderResourceView> specularLobeLut;
    Ptr<ID3D11SamplerState> environmentMipSampler;
    Ptr<ID3D11Texture2D> sphereTexture;
    Ptr<ID3D11ShaderResourceView> sphere;
    int width = 0, height = 0, sphereSize = 0;
};
