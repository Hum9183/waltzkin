#pragma once
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "environment.h"

struct ImGuiContext;

struct ViewportPixel {
    float red, green, blue, alpha;
};

struct ImageSize {
    int width;
    int height;
    bool operator==(ImageSize other) const { return width == other.width && height == other.height; }
    bool operator!=(ImageSize other) const { return !(*this == other); }
};

inline ImageSize fitImage(ImageSize image, ImageSize bounds)
{
    const double scale = (std::min)(static_cast<double>(bounds.width) / image.width,
                                    static_cast<double>(bounds.height) / image.height);
    return {(std::max)(1, static_cast<int>(image.width * scale)),
            (std::max)(1, static_cast<int>(image.height * scale))};
}

class Viewport {
public:
    static constexpr unsigned viewConstantCount = 16;
    static constexpr unsigned maxSpheres = 64;
    static constexpr unsigned sceneConstantCount = 5 + 3 * maxSpheres;
    struct EnvironmentTextures {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> sky, diffuse, specular, mips;
    };
    bool initialize(HWND window, HWND controls, const std::filesystem::path& shader);
    ~Viewport();
    bool drawControls(int width, int height);
    bool prepareEnvironment(const Environment& skybox, const std::filesystem::path& cache,
                            EnvironmentTextures& textures) const;
    void setEnvironment(const EnvironmentTextures& textures) { environmentTextures = textures; }
    bool draw(int width, int height, const float (&view)[viewConstantCount], const float (*scene)[4], bool raster,
              ImageSize renderSize, bool actualSize, const ViewportPixel* pixels, ImageSize imageSize, bool upload,
              int accumulatingSamples, int targetSamples,
              const std::filesystem::path* capture, bool& captured,
              const std::filesystem::path* imagePath, bool& imageSaved);

private:
    ImGuiContext* overlayContext = nullptr;
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    bool saveTexture(ID3D11Texture2D* texture, const std::filesystem::path& path);
    bool createDepth(ImageSize size, Ptr<ID3D11DepthStencilView>& view);
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext> context;
    Ptr<IDXGISwapChain1> swapchain;
    Ptr<ID3D11RenderTargetView> target;
    Ptr<IDXGISwapChain1> controlsSwapchain;
    Ptr<ID3D11RenderTargetView> controlsTarget;
    ImageSize controlsSize{};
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
    Ptr<ID3D11ShaderResourceView> dielectricAlbedoLut;
    Ptr<ID3D11SamplerState> lutSampler;
    Ptr<ID3D11ShaderResourceView> specularLobeLut;
    Ptr<ID3D11SamplerState> environmentMipSampler;
    Ptr<ID3D11Texture2D> sphereTexture;
    Ptr<ID3D11ShaderResourceView> sphere;
    int width = 0, height = 0;
    ImageSize sphereSize{};
};
