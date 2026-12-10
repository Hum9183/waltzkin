#include "viewport.h"

#include <algorithm>
#include <cstdint>
#include <d3dcompiler.h>
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

namespace {
constexpr char shader[] = R"(
Texture2D sky : register(t0);
Texture2D sphere : register(t1);
SamplerState skySampler : register(s0);
cbuffer View : register(b0) {
    float4 rotation;
    float exposure;
    float showSphere;
    float softClip;
    float knee;
};
struct Vertex {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};
Vertex vs(uint id : SV_VertexID) {
    Vertex output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.position = float4(output.uv * float2(2,-2) + float2(-1,1),0,1);
    return output;
}
float4 display(float3 radiance) {
    float3 rgb = max(0.0, exposure * radiance);
    if (softClip != 0) {
        const float shoulder = 1.0 - knee;
        const float3 excess = max(rgb - knee, 0.0);
        rgb = min(rgb, knee) + shoulder * (excess / (excess + shoulder));
    }
    rgb = saturate(rgb);
    return float4(lerp(12.92*rgb,1.055*pow(rgb,1.0/2.4)-0.055,step(0.0031308,rgb)),1);
}
float4 ps(Vertex input) : SV_TARGET {
    if (showSphere != 0) {
        uint w, h;
        sphere.GetDimensions(w, h);
        int2 xy = min(int2(input.uv * float2(w,h)), int2(w-1,h-1));
        float4 overlay = sphere.Load(int3(xy, 0));
        if (overlay.a > 0.5) return display(overlay.rgb);
    }
    float2 p = input.uv * float2(2,-2) + float2(-1,1);
    float sy = rotation.x, cy = rotation.y, sp = rotation.z, cp = rotation.w;
    float z = cp-sp*p.y;
    float3 dir = normalize(float3(cy*p.x+sy*z, cp*p.y+sp, -sy*p.x+cy*z));
    float2 uv = float2(0.5 + atan2(dir.x,dir.z)/6.283185307,
                       acos(clamp(dir.y,-1,1))/3.141592654);
    return display(sky.SampleLevel(skySampler, uv, 0).rgb);
}
)";
}

bool Viewport::initialize(HWND window, const Environment& skybox)
{
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                D3D11_SDK_VERSION, &device, nullptr, &context))) return false;
    Ptr<IDXGIDevice> dxgi;
    Ptr<IDXGIAdapter> adapter;
    Ptr<IDXGIFactory2> factory;
    if (FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;
    DXGI_SWAP_CHAIN_DESC1 swap{};
    swap.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    swap.SampleDesc.Count = 1;
    swap.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap.BufferCount = 2;
    swap.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(device.Get(), window, &swap,
                                              nullptr, nullptr, &swapchain))) return false;
    factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);

    Ptr<ID3DBlob> vs, ps;
    if (FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, nullptr, nullptr,
                          "vs", "vs_5_0", 0, 0, &vs, nullptr)) ||
        FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, nullptr, nullptr,
                          "ps", "ps_5_0", 0, 0, &ps, nullptr)) ||
        FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex)) ||
        FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel))) return false;
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = 32;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&buffer, nullptr, &constants))) return false;
    D3D11_SAMPLER_DESC sampling{};
    sampling.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampling.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampling.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampling.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device->CreateSamplerState(&sampling, &sampler))) return false;

    // RGB32F is kept in scene-linear units until the pixel shader applies exposure.
    static_assert(sizeof(waltzkin::Vec3) == 3 * sizeof(float));
    D3D11_TEXTURE2D_DESC image{};
    image.Width = Environment::width;
    image.Height = Environment::height;
    image.MipLevels = image.ArraySize = image.SampleDesc.Count = 1;
    image.Format = DXGI_FORMAT_R32G32B32_FLOAT;
    image.Usage = D3D11_USAGE_IMMUTABLE;
    image.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA source{skybox.data(), Environment::width * sizeof(waltzkin::Vec3), 0};
    Ptr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&image, &source, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &sky))) return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    if (!ImGui_ImplWin32_Init(window)) {
        ImGui::DestroyContext();
        return false;
    }
    if (!ImGui_ImplDX11_Init(device.Get(), context.Get())) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    return true;
}

bool Viewport::draw(int w, int h, const float (&view)[8],
                    const ViewportPixel* pixels, int imageSize, bool upload)
{
    if (w != width || h != height || !target) {
        context->OMSetRenderTargets(0, nullptr, nullptr);
        target.Reset();
        Ptr<ID3D11Texture2D> back;
        if (FAILED(swapchain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0)) ||
            FAILED(swapchain->GetBuffer(0, IID_PPV_ARGS(&back))) ||
            FAILED(device->CreateRenderTargetView(back.Get(), nullptr, &target))) return false;
        width = w;
        height = h;
    }
    if (pixels && imageSize != sphereSize) {
        sphere.Reset();
        sphereTexture.Reset();
        D3D11_TEXTURE2D_DESC image{};
        image.Width = image.Height = imageSize;
        image.MipLevels = image.ArraySize = image.SampleDesc.Count = 1;
        image.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        image.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&image, nullptr, &sphereTexture)) ||
            FAILED(device->CreateShaderResourceView(sphereTexture.Get(), nullptr, &sphere))) return false;
        sphereSize = imageSize;
        upload = true;
    }
    if (pixels && upload) {
        context->UpdateSubresource(sphereTexture.Get(), 0, nullptr, pixels,
                                   static_cast<UINT>(imageSize * sizeof(ViewportPixel)), 0);
    }

    const float black[4]{};
    context->ClearRenderTargetView(target.Get(), black);
    context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    const float side = static_cast<float>(std::min(w, h));
    const D3D11_VIEWPORT viewport{(w-side)*0.5f, (h-side)*0.5f, side, side, 0, 1};
    context->RSSetViewports(1, &viewport);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vertex.Get(), nullptr, 0);
    context->PSSetShader(pixel.Get(), nullptr, 0);
    context->UpdateSubresource(constants.Get(), 0, nullptr, view, 0, 0);
    context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
    context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    ID3D11ShaderResourceView* textures[]{sky.Get(), pixels ? sphere.Get() : nullptr};
    context->PSSetShaderResources(0, 2, textures);
    context->Draw(3, 0);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    return SUCCEEDED(swapchain->Present(1, 0));
}
