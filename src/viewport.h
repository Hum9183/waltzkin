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
    bool initialize(HWND window, const Environment& skybox);
    bool draw(int width, int height, const float (&view)[8],
              const ViewportPixel* pixels, int imageSize, bool upload);

private:
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext> context;
    Ptr<IDXGISwapChain1> swapchain;
    Ptr<ID3D11RenderTargetView> target;
    Ptr<ID3D11VertexShader> vertex;
    Ptr<ID3D11PixelShader> pixel;
    Ptr<ID3D11Buffer> constants;
    Ptr<ID3D11SamplerState> sampler;
    Ptr<ID3D11ShaderResourceView> sky;
    Ptr<ID3D11Texture2D> sphereTexture;
    Ptr<ID3D11ShaderResourceView> sphere;
    int width = 0, height = 0, sphereSize = 0;
};
