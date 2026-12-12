#include "viewport.h"
#include "indirect_lighting.h"
#include "render_cache.h"

#include <algorithm>
#include <iterator>
#include <cstdint>
#include <cmath>
#include <vector>
#include <fstream>
#include <cstdio>
#include <d3dcompiler.h>
#include <wincodec.h>
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

Viewport::~Viewport()
{
    if (overlayContext) {
        const auto previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(overlayContext);
        ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext(overlayContext);
        ImGui::SetCurrentContext(previous == overlayContext ? nullptr : previous);
    }
}

bool Viewport::initialize(HWND window, HWND controls, const std::filesystem::path& shader)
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
    if (FAILED(factory->CreateSwapChainForHwnd(device.Get(), controls, &swap,
                                              nullptr, nullptr, &controlsSwapchain))) return false;
    factory->MakeWindowAssociation(controls, DXGI_MWA_NO_ALT_ENTER);

    Ptr<ID3DBlob> vs, ps;
    if (FAILED(D3DCompileFromFile(shader.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                          "vs", "vs_5_0", 0, 0, &vs, nullptr)) ||
        FAILED(D3DCompileFromFile(shader.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                          "ps", "ps_5_0", 0, 0, &ps, nullptr)) ||
        FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex)) ||
        FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel))) return false;
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = viewConstantCount * sizeof(float);
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&buffer, nullptr, &constants))) return false;
    buffer.ByteWidth = sceneConstantCount * 16;
    if (FAILED(device->CreateBuffer(&buffer, nullptr, &sceneConstants))) return false;
    Ptr<ID3DBlob> meshVS, meshPS;
    if (FAILED(D3DCompileFromFile(shader.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                  "sphereVS", "vs_5_0", 0, 0, &meshVS, nullptr)) ||
        FAILED(D3DCompileFromFile(shader.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                  "spherePS", "ps_5_0", 0, 0, &meshPS, nullptr)) ||
        FAILED(device->CreateVertexShader(meshVS->GetBufferPointer(), meshVS->GetBufferSize(), nullptr, &meshVertex)) ||
        FAILED(device->CreatePixelShader(meshPS->GetBufferPointer(), meshPS->GetBufferSize(), nullptr, &meshPixel))) return false;
    const D3D11_INPUT_ELEMENT_DESC position{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,
                                            0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    if (FAILED(device->CreateInputLayout(&position, 1, meshVS->GetBufferPointer(),
                                        meshVS->GetBufferSize(), &meshLayout))) return false;
    Ptr<ID3DBlob> outline;
    if (FAILED(D3DCompileFromFile(shader.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                  "outlinePS", "ps_5_0", 0, 0, &outline, nullptr)) ||
        FAILED(device->CreatePixelShader(outline->GetBufferPointer(), outline->GetBufferSize(),
                                         nullptr, &outlinePixel))) return false;
    std::vector<waltzkin::Vec3> vertices;
    static constexpr int latitudeSegments = 96, longitudeSegments = 192;
    const auto point = [](int row, int column) {
        constexpr float pi = 3.14159265358979323846f;
        const float theta = pi * row / latitudeSegments;
        const float phi = 2 * pi * column / longitudeSegments;
        return waltzkin::Vec3{std::sin(theta)*std::cos(phi), std::cos(theta),
                              std::sin(theta)*std::sin(phi)};
    };
    for (int row = 0; row < latitudeSegments; ++row) {
        for (int column = 0; column < longitudeSegments; ++column) {
            const auto a = point(row,column), b = point(row+1,column);
            const auto c = point(row,column+1), d = point(row+1,column+1);
            vertices.insert(vertices.end(), {a,b,c,c,b,d});
        }
    }
    meshVertexCount = static_cast<UINT>(vertices.size());
    D3D11_BUFFER_DESC geometry{};
    geometry.ByteWidth = meshVertexCount * sizeof(waltzkin::Vec3);
    geometry.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    geometry.Usage = D3D11_USAGE_IMMUTABLE;
    const D3D11_SUBRESOURCE_DATA verticesData{vertices.data(), 0, 0};
    if (FAILED(device->CreateBuffer(&geometry, &verticesData, &mesh))) return false;
    D3D11_RASTERIZER_DESC rasterizer{};
    rasterizer.FillMode = D3D11_FILL_SOLID;
    rasterizer.CullMode = D3D11_CULL_NONE;
    rasterizer.DepthClipEnable = TRUE;
    if (FAILED(device->CreateRasterizerState(&rasterizer, &meshRasterizer))) return false;
    D3D11_SAMPLER_DESC sampling{};
    sampling.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampling.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampling.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampling.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device->CreateSamplerState(&sampling, &sampler))) return false;

    auto mipSampling = sampling;
    mipSampling.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (FAILED(device->CreateSamplerState(&mipSampling, &environmentMipSampler))) return false;

    const auto makeIndirectTexture = [&](UINT w, UINT h, UINT layers, DXGI_FORMAT format,
                                    const D3D11_SUBRESOURCE_DATA* data,
                                    Ptr<ID3D11ShaderResourceView>& view) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.Width = w;
        desc.Height = h;
        desc.ArraySize = layers;
        desc.Format = format;
        Ptr<ID3D11Texture2D> map;
        return SUCCEEDED(device->CreateTexture2D(&desc, data, &map)) &&
               SUCCEEDED(device->CreateShaderResourceView(map.Get(), nullptr, &view));
    };
    constexpr auto lobeLayerCount = [] {
        int count = 0;
        for (int lobes : indirect::specularLobeCounts) count += 2 * lobes;
        return count;
    }();
    constexpr auto lutValues = indirect::lutSize * indirect::lutSize * 4;
    constexpr UINT lutPitch = indirect::lutSize * 4 * sizeof(float);
    std::array<std::vector<float>, lobeLayerCount + 1> layers;
    for (auto& layer : layers) layer.resize(lutValues);
    // Bump the cache version when the integration or lobe fitting changes.
    const auto cache = shader.parent_path() / L"render-cache" / L"brdf-v2.bin";
    if (!renderCache::read(cache, [&](auto& file) {
        for (auto& layer : layers) if (!renderCache::readValues(file, layer)) return false;
        return true;
    })) {
        layers.front() = indirect::integrateBrdf();
        auto destination = std::next(layers.begin());
        const auto append = [&](auto fitted) {
            destination = std::move(fitted.begin(), fitted.end(), destination);
        };
        append(indirect::fitSpecularLobes<indirect::specularLobeCounts[0]>());
        append(indirect::fitSpecularLobes<indirect::specularLobeCounts[1]>());
        append(indirect::fitSpecularLobes<indirect::specularLobeCounts[2]>());
        append(indirect::fitSpecularLobes<indirect::specularLobeCounts[3]>());
        renderCache::write(cache, [&](auto& file) {
            for (const auto& layer : layers) if (!renderCache::writeValues(file, layer)) return false;
            return true;
        });
    }
    const D3D11_SUBRESOURCE_DATA lutData{layers.front().data(), lutPitch, 0};
    waltzkin::setGgxEnergyTable(layers.front(), indirect::lutSize);
    if (!makeIndirectTexture(indirect::lutSize, indirect::lutSize, 1,
                        DXGI_FORMAT_R32G32B32A32_FLOAT, &lutData, brdfLut)) return false;
    constexpr int dielectricSliceValues = 2 * indirect::lutSize * indirect::lutSize;
    constexpr UINT dielectricPitch = 2 * indirect::lutSize * sizeof(float);
    constexpr int dielectricSlices = waltzkin::dielectricAlbedoIorCount;
    const auto dielectricCache = cache.parent_path() / L"dielectric-albedo-v1.bin";
    std::vector<float> dielectric(dielectricSliceValues * dielectricSlices);
    if (!renderCache::read(dielectricCache, [&](auto& file) { return renderCache::readValues(file, dielectric); })) {
        dielectric = indirect::integrateDielectricAlbedo();
        renderCache::write(dielectricCache, [&](auto& file) { return renderCache::writeValues(file, dielectric); });
    }
    waltzkin::setDielectricAlbedoTable(dielectric, indirect::lutSize);
    std::array<D3D11_SUBRESOURCE_DATA, dielectricSlices> dielectricData{};
    for (int slice = 0; slice < dielectricSlices; ++slice) {
        dielectricData[slice] = {dielectric.data() + slice * dielectricSliceValues, dielectricPitch, 0};
    }
    if (!makeIndirectTexture(indirect::lutSize, indirect::lutSize, dielectricSlices,
                             DXGI_FORMAT_R32G32_FLOAT, dielectricData.data(), dielectricAlbedoLut)) return false;
    std::array<D3D11_SUBRESOURCE_DATA, lobeLayerCount> lobeData{};
    for (std::size_t i = 0; i < lobeData.size(); ++i) {
        lobeData[i] = {layers[i + 1].data(), lutPitch, 0};
    }
    if (!makeIndirectTexture(indirect::lutSize, indirect::lutSize, static_cast<UINT>(lobeData.size()),
                        DXGI_FORMAT_R32G32B32A32_FLOAT, lobeData.data(), specularLobeLut)) return false;
    sampling.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(device->CreateSamplerState(&sampling, &lutSampler))) return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    if (!ImGui_ImplWin32_Init(controls)) {
        ImGui::DestroyContext();
        return false;
    }
    if (!ImGui_ImplDX11_Init(device.Get(), context.Get())) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    auto* controlsContext = ImGui::GetCurrentContext();
    overlayContext = ImGui::CreateContext();
    ImGui::SetCurrentContext(overlayContext);
    ImGui::GetIO().IniFilename = nullptr;
    if (!ImGui_ImplDX11_Init(device.Get(), context.Get())) {
        ImGui::DestroyContext(overlayContext);
        overlayContext = nullptr;
        ImGui::SetCurrentContext(controlsContext);
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    ImGui::SetCurrentContext(controlsContext);
    return true;
}

bool Viewport::prepareEnvironment(const Environment& skybox, const std::filesystem::path& cache,
                                  EnvironmentTextures& textures) const
{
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
    EnvironmentTextures prepared;
    Ptr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&image, &source, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &prepared.sky))) return false;

    const auto makeIndirectTexture = [&](UINT w, UINT h, UINT layers, DXGI_FORMAT format,
                                    const D3D11_SUBRESOURCE_DATA* data,
                                    Ptr<ID3D11ShaderResourceView>& view) {
        auto desc = image;
        desc.Width = w;
        desc.Height = h;
        desc.ArraySize = layers;
        desc.Format = format;
        Ptr<ID3D11Texture2D> map;
        return SUCCEEDED(device->CreateTexture2D(&desc, data, &map)) &&
               SUCCEEDED(device->CreateShaderResourceView(map.Get(), nullptr, &view));
    };
    const indirect::SourceMips indirectSource(skybox);
    auto mipImage = image;
    mipImage.Width = indirect::SourceMips::baseWidth;
    mipImage.Height = mipImage.Width / 2;
    const auto& mipLevels = indirectSource.mipLevels();
    mipImage.MipLevels = static_cast<UINT>(mipLevels.size());
    std::vector<D3D11_SUBRESOURCE_DATA> mipData;
    for (UINT level = 0; level < mipImage.MipLevels; ++level) {
        const UINT mipWidth = mipImage.Width >> level;
        mipData.push_back({mipLevels[level].data(), mipWidth * static_cast<UINT>(sizeof(waltzkin::Vec3)), 0});
    }
    Ptr<ID3D11Texture2D> mipTexture;
    if (FAILED(device->CreateTexture2D(&mipImage, mipData.data(), &mipTexture)) ||
        FAILED(device->CreateShaderResourceView(mipTexture.Get(), nullptr, &prepared.mips))) return false;
    std::array<std::vector<waltzkin::Vec3>, indirect::levels> filtered;
    for (auto& layer : filtered) layer.resize(indirect::width * indirect::height);
    if (!renderCache::read(cache, [&](auto& file) {
        for (auto& layer : filtered) if (!renderCache::readValues(file, layer)) return false;
        return true;
    })) {
        filtered.front() = indirect::convolveDiffuse(skybox);
        for (int level = 1; level < indirect::levels; ++level) {
            filtered[level] = indirect::convolveSpecular(indirectSource, static_cast<float>(level) / (indirect::levels - 1));
        }
        renderCache::write(cache, [&](auto& file) {
            for (const auto& layer : filtered) if (!renderCache::writeValues(file, layer)) return false;
            return true;
        });
    }
    constexpr UINT pitch = indirect::width * sizeof(waltzkin::Vec3);
    const D3D11_SUBRESOURCE_DATA diffuseData{filtered.front().data(), pitch, 0};
    if (!makeIndirectTexture(indirect::width, indirect::height, 1, image.Format, &diffuseData, prepared.diffuse)) return false;
    D3D11_SUBRESOURCE_DATA specularData[indirect::levels - 1]{};
    for (int level = 1; level < indirect::levels; ++level) {
        specularData[level - 1] = {filtered[level].data(), pitch, 0};
    }
    if (!makeIndirectTexture(indirect::width, indirect::height, indirect::levels - 1,
                        image.Format, specularData, prepared.specular)) return false;
    textures = std::move(prepared);
    return true;
}

bool Viewport::createDepth(ImageSize size, Ptr<ID3D11DepthStencilView>& view)
{
    D3D11_TEXTURE2D_DESC image{};
    image.Width = size.width;
    image.Height = size.height;
    image.MipLevels = image.ArraySize = image.SampleDesc.Count = 1;
    image.Format = DXGI_FORMAT_D32_FLOAT;
    image.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    Ptr<ID3D11Texture2D> texture;
    return SUCCEEDED(device->CreateTexture2D(&image, nullptr, &texture)) &&
           SUCCEEDED(device->CreateDepthStencilView(texture.Get(), nullptr, view.ReleaseAndGetAddressOf()));
}

bool Viewport::draw(int w, int h, const float (&view)[viewConstantCount], const float (*scene)[4], bool raster,
                    ImageSize renderSize, bool actualSize, const ViewportPixel* pixels, ImageSize imageSize, bool upload,
                    int accumulatingSamples, int targetSamples,
                    const std::filesystem::path* capture, bool& captured,
                    const std::filesystem::path* imagePath, bool& imageSaved)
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
        if (!createDepth({w, h}, depth)) return false;
    }
    if (pixels && imageSize != sphereSize) {
        sphere.Reset();
        sphereTexture.Reset();
        D3D11_TEXTURE2D_DESC image{};
        image.Width = imageSize.width;
        image.Height = imageSize.height;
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
                                   static_cast<UINT>(imageSize.width * sizeof(ViewportPixel)), 0);
    }

    const auto fitted = actualSize ? renderSize : fitImage(renderSize, {w, h});
    const D3D11_VIEWPORT viewport{static_cast<float>((w-fitted.width)/2), static_cast<float>((h-fitted.height)/2),
                                  static_cast<float>(fitted.width), static_cast<float>(fitted.height), 0, 1};
    const auto drawScene = [&](ID3D11RenderTargetView* color, ID3D11DepthStencilView* sceneDepth,
                               const D3D11_VIEWPORT& area, bool showOutline) {
        const float black[4]{};
        context->ClearRenderTargetView(color, black);
        context->OMSetRenderTargets(1, &color, nullptr);
        context->RSSetViewports(1, &area);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->IASetInputLayout(nullptr);
        context->RSSetState(nullptr);
        context->OMSetDepthStencilState(nullptr, 0);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->UpdateSubresource(constants.Get(), 0, nullptr, view, 0, 0);
        context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->PSSetSamplers(0, 1, sampler.GetAddressOf());
        ID3D11ShaderResourceView* textures[]{environmentTextures.sky.Get(), pixels ? sphere.Get() : nullptr};
        context->PSSetShaderResources(0, 2, textures);
        context->Draw(3, 0);
        if (scene) {
            context->UpdateSubresource(sceneConstants.Get(), 0, nullptr, scene, 0, 0);
            context->PSSetConstantBuffers(1, 1, sceneConstants.GetAddressOf());
        }
        if (raster) {
            ID3D11ShaderResourceView* indirectMaps[]{environmentTextures.diffuse.Get(), environmentTextures.specular.Get(),
                brdfLut.Get(), environmentTextures.mips.Get(), specularLobeLut.Get(), dielectricAlbedoLut.Get()};
            context->PSSetShaderResources(2, ARRAYSIZE(indirectMaps), indirectMaps);
            ID3D11SamplerState* indirectSamplers[]{lutSampler.Get(), environmentMipSampler.Get()};
            context->PSSetSamplers(1, 2, indirectSamplers);
            context->ClearDepthStencilView(sceneDepth, D3D11_CLEAR_DEPTH, 1, 0);
            context->OMSetRenderTargets(1, &color, sceneDepth);
            context->RSSetState(meshRasterizer.Get());
            context->IASetInputLayout(meshLayout.Get());
            const UINT stride = sizeof(waltzkin::Vec3), offset = 0;
            context->IASetVertexBuffers(0, 1, mesh.GetAddressOf(), &stride, &offset);
            context->VSSetShader(meshVertex.Get(), nullptr, 0);
            context->PSSetShader(meshPixel.Get(), nullptr, 0);
            ID3D11Buffer* buffers[]{constants.Get(), sceneConstants.Get()};
            context->VSSetConstantBuffers(0, 2, buffers);
            context->PSSetConstantBuffers(0, 2, buffers);
            context->DrawInstanced(meshVertexCount, static_cast<UINT>(scene[sceneConstantCount - 2][0]), 0, 0);
        }
        if (showOutline && scene && scene[0][3] >= 0) {
            context->OMSetRenderTargets(1, &color, nullptr);
            context->IASetInputLayout(nullptr);
            context->RSSetState(nullptr);
            context->VSSetShader(vertex.Get(), nullptr, 0);
            context->PSSetShader(outlinePixel.Get(), nullptr, 0);
            context->Draw(3, 0);
        }
    };
    if (imagePath) {
        D3D11_TEXTURE2D_DESC output{};
        output.Width = renderSize.width;
        output.Height = renderSize.height;
        output.MipLevels = output.ArraySize = output.SampleDesc.Count = 1;
        output.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        output.BindFlags = D3D11_BIND_RENDER_TARGET;
        Ptr<ID3D11Texture2D> texture;
        Ptr<ID3D11RenderTargetView> outputTarget;
        Ptr<ID3D11DepthStencilView> outputDepth;
        if (SUCCEEDED(device->CreateTexture2D(&output, nullptr, &texture)) &&
            SUCCEEDED(device->CreateRenderTargetView(texture.Get(), nullptr, &outputTarget)) &&
            (!raster || createDepth(renderSize, outputDepth))) {
            const D3D11_VIEWPORT area{0, 0, static_cast<float>(renderSize.width),
                                      static_cast<float>(renderSize.height), 0, 1};
            drawScene(outputTarget.Get(), outputDepth.Get(), area, false);
            imageSaved = saveTexture(texture.Get(), *imagePath);
        }
    }
    drawScene(target.Get(), depth.Get(), viewport, true);
    Ptr<ID3D11Texture2D> back;
    captured = capture && SUCCEEDED(swapchain->GetBuffer(0, IID_PPV_ARGS(&back))) &&
               saveTexture(back.Get(), *capture);
    if (targetSamples > 0) {
        auto* controlsContext = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(overlayContext);
        ImGui::GetIO().DisplaySize = ImVec2(static_cast<float>(w), static_cast<float>(h));
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        char samples[40];
        std::snprintf(samples, sizeof(samples), "%4d / %d spp", accumulatingSamples, targetSamples);
        const float left = std::max(0.0f, viewport.TopLeftX);
        const float right = std::min(static_cast<float>(w), viewport.TopLeftX + viewport.Width);
        const float top = std::max(0.0f, viewport.TopLeftY);
        const float badgeWidth = std::min(240.0f, std::max(1.0f, right - left - 20.0f));
        const ImVec2 minimum(right - badgeWidth - 10.0f, top + 10.0f);
        const auto& style = ImGui::GetStyle();
        const float lineHeight = ImGui::GetTextLineHeight();
        const float barHeight = ImGui::GetFrameHeight();
        const ImVec2 maximum(minimum.x + badgeWidth, minimum.y + lineHeight + barHeight + 16.0f);
        const float textX = minimum.x + 8.0f;
        const float barY = minimum.y + lineHeight + 10.0f;
        const float countX = maximum.x - 8.0f - ImGui::CalcTextSize(samples).x;
        const float barWidth = std::max(0.0f, countX - style.ItemSpacing.x - textX);
        const float progressWidth = barWidth * std::clamp(static_cast<float>(accumulatingSamples) / targetSamples,
                                                        0.0f, 1.0f);
        const auto progressColor = ImGui::GetColorU32(ImVec4(1.0f, 0.43f, 0.35f, 1.0f));
        auto* overlay = ImGui::GetForegroundDrawList();
        overlay->PushClipRect(minimum, maximum, true);
        overlay->AddRectFilled(minimum, maximum, IM_COL32(12, 16, 23, 224), 4.0f);
        overlay->AddCircleFilled(ImVec2(textX + 4.0f, minimum.y + 6.0f + lineHeight * 0.5f), 4.0f, progressColor);
        overlay->AddText(ImVec2(textX + 8.0f + style.ItemSpacing.x, minimum.y + 6.0f),
                         progressColor, "Accumulating");
        overlay->AddRectFilled(ImVec2(textX, barY), ImVec2(textX + barWidth, barY + barHeight),
                               ImGui::GetColorU32(ImGuiCol_FrameBg));
        if (progressWidth > 0.0f) {
            overlay->AddRectFilled(ImVec2(textX, barY), ImVec2(textX + progressWidth, barY + barHeight), progressColor);
        }
        overlay->AddText(ImVec2(countX, barY + style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), samples);
        overlay->PopClipRect();
        ImGui::Render();
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        ImGui::SetCurrentContext(controlsContext);
    }
    return SUCCEEDED(swapchain->Present(1, 0));
}

bool Viewport::drawControls(int w, int h)
{
    const ImageSize size{w, h};
    if (size != controlsSize || !controlsTarget) {
        context->OMSetRenderTargets(0, nullptr, nullptr);
        controlsTarget.Reset();
        Ptr<ID3D11Texture2D> back;
        if (FAILED(controlsSwapchain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0)) ||
            FAILED(controlsSwapchain->GetBuffer(0, IID_PPV_ARGS(&back))) ||
            FAILED(device->CreateRenderTargetView(back.Get(), nullptr, &controlsTarget))) return false;
        controlsSize = size;
    }
    const float background[]{0.08f, 0.08f, 0.08f, 1.0f};
    context->ClearRenderTargetView(controlsTarget.Get(), background);
    context->OMSetRenderTargets(1, controlsTarget.GetAddressOf(), nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    return SUCCEEDED(controlsSwapchain->Present(0, 0));
}

bool Viewport::saveTexture(ID3D11Texture2D* texture, const std::filesystem::path& path)
{
    Ptr<ID3D11Texture2D> staging;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return false;
    context->CopyResource(staging.Get(), texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
    if (path.extension() != L".bmp") {
        const auto& container = _wcsicmp(path.extension().c_str(), L".png") == 0
            ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg;
        const auto encode = [&]() {
            Ptr<IWICImagingFactory> factory;
            Ptr<IWICStream> stream;
            Ptr<IWICBitmapEncoder> encoder;
            Ptr<IWICBitmapFrameEncode> frame;
            Ptr<IWICBitmap> bitmap;
            WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
            return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                              IID_PPV_ARGS(&factory))) &&
                   SUCCEEDED(factory->CreateStream(&stream)) &&
                   SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
                   SUCCEEDED(factory->CreateEncoder(container, nullptr, &encoder)) &&
                   SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
                   SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
                   SUCCEEDED(frame->Initialize(nullptr)) &&
                   SUCCEEDED(frame->SetSize(desc.Width, desc.Height)) &&
                   SUCCEEDED(frame->SetPixelFormat(&format)) &&
                   SUCCEEDED(factory->CreateBitmapFromMemory(desc.Width, desc.Height, GUID_WICPixelFormat32bppBGR,
                       mapped.RowPitch, mapped.RowPitch * desc.Height, static_cast<BYTE*>(mapped.pData), &bitmap)) &&
                   SUCCEEDED(frame->WriteSource(bitmap.Get(), nullptr)) &&
                   SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
        };
        const bool saved = encode();
        context->Unmap(staging.Get(), 0);
        return saved;
    }
    const DWORD rowBytes = desc.Width * 4;
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(info);
    header.bfSize = header.bfOffBits + rowBytes * desc.Height;
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(desc.Width);
    info.biHeight = -static_cast<LONG>(desc.Height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    for (UINT y = 0; y < desc.Height && out; ++y) {
        out.write(static_cast<const char*>(mapped.pData) + std::size_t(y)*mapped.RowPitch, rowBytes);
    }
    context->Unmap(staging.Get(), 0);
    out.close();
    return static_cast<bool>(out);
}
