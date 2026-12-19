#include "viewport.h"
#include "gpu_benchmark.h"
#include "indirect_lighting.h"
#include "render_cache.h"

#include <algorithm>
#include <iterator>
#include <type_traits>
#include <cstdint>
#include <cmath>
#include <vector>
#include <fstream>
#include <cstdio>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <wincodec.h>
#include "imgui.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_win32.h"

using namespace gpu;
namespace
{
using SharedVertex = waltzkin::Mesh::SharedVertex;
constexpr UINT textureCount = 11;
constexpr UINT outputSlot = 2 * frameCount;
constexpr UINT traceStart = frameCount * textureCount;
constexpr UINT imguiStart = traceStart + 14;
constexpr DXGI_FORMAT halfFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT lightFormat = DXGI_FORMAT_R11G11B10_FLOAT;
constexpr UINT srvCount = imguiStart + 64;
constexpr UINT alignConstant(UINT n)
{
    return (n + 255) & ~255u;
}
constexpr UINT sceneOffset = alignConstant(Viewport::viewConstantCount * sizeof(float));
constexpr UINT metalOffset = sceneOffset + alignConstant(Viewport::sceneConstantCount * 16);
constexpr UINT shadowOffset = metalOffset + alignConstant(Viewport::maxSpheres * sizeof(Viewport::MetalFit));
constexpr UINT constantBytes = shadowOffset + 256;

void area(List *list, D3D12_VIEWPORT viewport, ImageSize bounds)
{
    const D3D12_RECT rect{0, 0, bounds.width, bounds.height};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &rect);
}
void geometry(List *list, ID3D12Resource *buffer, UINT stride)
{
    D3D12_VERTEX_BUFFER_VIEW vb{buffer->GetGPUVirtualAddress(), static_cast<UINT>(buffer->GetDesc().Width), stride};
    list->IASetVertexBuffers(0, 1, &vb);
}
} // namespace

bool Viewport::waitIdle() const
{
    for (auto *window : {&display, &settings})
        for (const auto &f : window->frames)
            if (!f.commands.wait()) return false;
    return true;
}
Viewport::~Viewport()
{
    waitIdle();
    if (!debugLog.empty()) {
        Ptr<ID3D12InfoQueue> messages;
        if (FAILED(gpuDevice.device.As(&messages))) return;
        std::ofstream log(debugLog);
        const auto count = messages->GetNumStoredMessages();
        log << "D3D12 messages: " << count << "\n";
        for (UINT64 i = 0; i < count; ++i) {
            SIZE_T size = 0;
            if (FAILED(messages->GetMessage(i, nullptr, &size))) continue;
            std::vector<BYTE> storage(size);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            if (SUCCEEDED(messages->GetMessage(i, message, &size)))
                log << message->Severity << " " << message->pDescription << "\n";
        }
    }
}
void Viewport::shutdownUI()
{
    waitIdle();
    auto *previous = ImGui::GetCurrentContext();
    if (overlayContext) {
        ImGui::SetCurrentContext(overlayContext);
        ImGui_ImplDX12_Shutdown();
        ImGui::DestroyContext(overlayContext);
        overlayContext = nullptr;
        ImGui::SetCurrentContext(previous);
    }
    ImGui_ImplDX12_Shutdown();
}
bool Viewport::initRenderer()
{
    ImGui_ImplDX12_InitInfo init;
    init.Device = gpuDevice.device.Get();
    init.CommandQueue = gpuDevice.queue.Get();
    init.NumFramesInFlight = frameCount;
    init.RTVFormat = colorFormat;
    init.SrvDescriptorHeap = srv.heap.Get();
    init.UserData = this;
    init.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo *info, D3D12_CPU_DESCRIPTOR_HANDLE *cpu,
                                   D3D12_GPU_DESCRIPTOR_HANDLE *gpuHandle) {
        auto &self = *static_cast<Viewport *>(info->UserData);
        IM_ASSERT(!self.freeDescriptors.empty());
        const auto index = self.freeDescriptors.back();
        self.freeDescriptors.pop_back();
        *cpu = self.srv.cpu(index);
        *gpuHandle = self.srv.gpu(index);
    };
    init.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo *info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                                  D3D12_GPU_DESCRIPTOR_HANDLE) {
        auto &self = *static_cast<Viewport *>(info->UserData);
        self.freeDescriptors.push_back(static_cast<UINT>((cpu.ptr - self.srv.cpu(0).ptr) / self.srv.step));
    };
    return ImGui_ImplDX12_Init(&init);
}

bool Viewport::initPipelines(const std::filesystem::path &shader)
{
    auto *device = gpuDevice.device.Get();
    D3D12_STATIC_SAMPLER_DESC samplers[4]{};
    for (UINT i = 0; i < 4; ++i) {
        auto &s = samplers[i];
        s.ShaderRegister = i;
        s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        s.Filter = i == 2   ? D3D12_FILTER_MIN_MAG_MIP_LINEAR
                   : i == 3 ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT
                            : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        s.AddressU = i == 0 || i == 2 ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s.MaxAnisotropy = 1;
        s.ComparisonFunc = i == 3 ? D3D12_COMPARISON_FUNC_LESS_EQUAL : D3D12_COMPARISON_FUNC_NEVER;
        s.MaxLOD = D3D12_FLOAT32_MAX;
    }
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, textureCount, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[11]{};
    for (UINT i = 0; i < 4; i++) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[i].Descriptor.ShaderRegister = i;
    }
    params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[4].DescriptorTable = {1, &range};
    params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[5].Descriptor.ShaderRegister = textureCount;
    params[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_DESCRIPTOR_RANGE reflectionRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 7, 12, 0, 0};
    params[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[6].DescriptorTable = {1, &reflectionRange};
    params[6].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[7].Constants = {4, 0, 14};
    for (UINT i = 0; i < 3; ++i) {
        params[8 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[8 + i].Descriptor.ShaderRegister = 19 + i;
        params[8 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC signature{11, params, 4, samplers,
                                        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    Ptr<ID3DBlob> blob;
    if (FAILED(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)) ||
        FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root))))
        return false;
    using Vertex = waltzkin::Mesh::RasterVertex;
    const D3D12_INPUT_ELEMENT_DESC attributes[]{
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, position)},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, normal)},
        {"NORMAL", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, geometric)},
        {"BLENDINDICES", 0, DXGI_FORMAT_R32_UINT, 0, offsetof(Vertex, slot)}};
    const D3D12_INPUT_ELEMENT_DESC sharedAttributes[]{
        attributes[0], attributes[1], {"BLENDINDICES", 0, DXGI_FORMAT_R32_UINT, 0, offsetof(SharedVertex, slot)}};
    const D3D_SHADER_MACRO faces[]{{"FACE_BUFFER", "1"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO metalFaces[]{{"FACE_BUFFER", "1"}, {"BELCOUR", "1"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO defines[]{{"BELCOUR", "1"}, {nullptr, nullptr}};
    auto compile = [&](const char *name, const char *target, Ptr<ID3DBlob> &output, const D3D_SHADER_MACRO *macros = nullptr) {
        Ptr<ID3DBlob> errors;
        HRESULT hr = D3DCompileFromFile(shader.c_str(), macros, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                        name, target, 0, 0, &output, &errors);
        if (errors) OutputDebugStringA(static_cast<const char *>(errors->GetBufferPointer()));
        return SUCCEEDED(hr);
    };
    Ptr<ID3DBlob> vs, ps, sphereVS, importedVS, lit, metal, shadowVS, outlinePS, solidPS, sharedVS, facePS, faceMetalPS;
    if (!compile("vs", "vs_5_0", vs) || !compile("ps", "ps_5_0", ps) || !compile("sphereVS", "vs_5_0", sphereVS) ||
        !compile("importedVS", "vs_5_0", importedVS) || !compile("spherePS", "ps_5_0", lit) ||
        !compile("spherePS", "ps_5_0", metal, defines) || !compile("shadowVS", "vs_5_0", shadowVS) ||
        !compile("sharedVS", "vs_5_0", sharedVS) || !compile("spherePS", "ps_5_0", facePS, faces) ||
        !compile("spherePS", "ps_5_0", faceMetalPS, metalFaces) ||
        !compile("solidPS", "ps_5_0", solidPS) || !compile("outlinePS", "ps_5_0", outlinePS))
        return false;
    const D3D_SHADER_MACRO reflection[]{{"FACE_BUFFER","1"},{"REFLECTION","1"},{nullptr,nullptr}};
    const D3D_SHADER_MACRO bvh[]{{"TRACE_MESH","1"},{nullptr,nullptr}};
    Ptr<ID3DBlob> g, t, b, f, c;
    if (!compile("tracePS","ps_5_0",b,bvh)) return false;
    if (!compile("spherePS","ps_5_0",g,reflection) || !compile("tracePS","ps_5_0",t) ||
        !compile("filterPS","ps_5_0",f) || !compile("resolvePS","ps_5_0",c)) return false;
    auto make = [&](Pipeline &result, const Ptr<ID3DBlob> &vertex, const Ptr<ID3DBlob> &pixel, UINT inputs) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
        if (pixel) {
            desc.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = colorFormat;
            if (pixel.Get() == g.Get()) {
                desc.NumRenderTargets = 3;
                desc.RTVFormats[0] = halfFormat;
                desc.RTVFormats[1] = desc.RTVFormats[2] = lightFormat;
            }
            if (pixel.Get() == f.Get()) {
                desc.NumRenderTargets = 2;
                desc.RTVFormats[1] = halfFormat;
            }
            if (pixel.Get() == t.Get() || pixel.Get() == b.Get() || pixel.Get() == f.Get()) desc.RTVFormats[0] = halfFormat;
        }
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.SampleMask = UINT_MAX;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        if (inputs) {
            desc.InputLayout = {inputs == 3 ? sharedAttributes : attributes, inputs};
            desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            desc.DepthStencilState.DepthEnable = TRUE;
            desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        }
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.SampleDesc.Count = 1;
        return SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&result)));
    };
    return make(gbuffer, sharedVS, g, 3) && make(trace, vs, t, 0) && make(traceMesh, vs, b, 0) && make(smooth, vs, f, 0) &&
           make(composite, vs, c, 0) && make(background, vs, ps, 0) && make(outline, vs, outlinePS, 0) && make(shadow, shadowVS, {}, 1) &&
           make(sharedLit[0], sharedVS, facePS, 3) && make(sharedLit[1], sharedVS, faceMetalPS, 3) &&
           make(sharedDepth, sharedVS, {}, 3) && make(sharedSolid, sharedVS, solidPS, 3) &&
           make(depthOnly[0], sphereVS, {}, 1) && make(depthOnly[1], importedVS, {}, 4) &&
           make(solid[0], sphereVS, solidPS, 1) && make(solid[1], importedVS, solidPS, 4) &&
           make(balls[0], sphereVS, lit, 1) && make(balls[1], sphereVS, metal, 1) &&
           make(legacyLit, importedVS, lit, 4);
}

bool Viewport::initialize(HWND window, HWND controls, const std::filesystem::path &shader)
{
    if (!gpuDevice.init()) return false;
    benchmarkPath = shader.parent_path() / L"gpu-benchmark.csv";
    profiler.init(gpuDevice); // Optional on devices without timestamp support.
    if (GetEnvironmentVariableW(L"WALTZKIN_D3D12_DEBUG", nullptr, 0))
        debugLog = shader.parent_path() / L"d3d12.log";
    auto *device = gpuDevice.device.Get();
    if (!rtv.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, outputSlot + 9) ||
        !dsv.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 4) ||
        !srv.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, srvCount) || !initPipelines(shader))
        return false;
    for (UINT i = imguiStart; i < srvCount; ++i)
        freeDescriptors.push_back(i);
    Ptr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    auto createWindow = [&](Window &target, HWND hwnd, UINT base) {
        target.base = base;
        DXGI_SWAP_CHAIN_DESC1 swap{};
        swap.Format = colorFormat;
        swap.SampleDesc.Count = 1;
        swap.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swap.BufferCount = frameCount;
        swap.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        Ptr<IDXGISwapChain1> chain;
        if (FAILED(factory->CreateSwapChainForHwnd(gpuDevice.queue.Get(), hwnd, &swap, nullptr, nullptr, &chain)) ||
            FAILED(chain.As(&target.chain)))
            return false;
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        return true;
    };
    if (!createWindow(display, window, 0) || !createWindow(settings, controls, frameCount)) return false;
    for (auto &frame : display.frames)
        if (!gpuDevice.buffer(frame.constants, constantBytes, D3D12_HEAP_TYPE_UPLOAD)) return false;

    std::vector<waltzkin::Vec3> vertices;
    static constexpr int latitudeSegments = 96, longitudeSegments = 192;
    const auto point = [](int row, int column) {
        constexpr float pi = 3.14159265358979323846f;
        const float theta = pi * row / latitudeSegments;
        const float phi = 2 * pi * column / longitudeSegments;
        return waltzkin::Vec3{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
    };
    for (int row = 0; row < latitudeSegments; ++row) {
        for (int column = 0; column < longitudeSegments; ++column) {
            const auto a = point(row, column), b = point(row + 1, column);
            const auto c = point(row, column + 1), d = point(row + 1, column + 1);
            vertices.insert(vertices.end(), {a, b, c, c, b, d});
        }
    }
    meshVertexCount = static_cast<UINT>(vertices.size());
    if (!gpuDevice.uploadBuffer(mesh, vertices.data(), meshVertexCount * sizeof(waltzkin::Vec3),
                                D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER)) return false;
    constexpr auto lobeLayerCount = [] {
        int count = 0;
        for (int lobes : indirect::specularLobeCounts)
            count += 2 * lobes;
        return count;
    }();
    constexpr auto lutValues = indirect::lutSize * indirect::lutSize * 4;
    constexpr UINT lutPitch = indirect::lutSize * 4 * sizeof(float);
    // Extra array: one Split-Sum integral, then one per fitted lobe.
    constexpr int metalStart = lobeLayerCount + 1;
    constexpr int metalLayers = 1 + lobeLayerCount / 2;
    std::array<std::vector<float>, metalStart + metalLayers> layers;
    for (auto &layer : layers)
        layer.resize(lutValues);
    // Bump the cache version when the integration or lobe fitting changes.
    const auto cache = shader.parent_path() / L"render-cache" / L"brdf-v3.bin";
    if (!renderCache::read(cache, [&](auto &file) {
            for (auto &layer : layers)
                if (!renderCache::readValues(file, layer)) return false;
            return true;
        })) {
        layers.front() = indirect::integrateBrdf(&layers[metalStart]);
        auto destination = std::next(layers.begin());
        const auto append = [&](auto count) {
            constexpr int lobes = decltype(count)::value;
            // Array slice zero is Split-Sum. Counts 1, 2, 4, 8 start at their own index.
            auto fitted = indirect::fitSpecularLobes<lobes>(&layers[metalStart + lobes]);
            destination = std::move(fitted.begin(), fitted.end(), destination);
        };
        append(std::integral_constant<int, indirect::specularLobeCounts[0]>{});
        append(std::integral_constant<int, indirect::specularLobeCounts[1]>{});
        append(std::integral_constant<int, indirect::specularLobeCounts[2]>{});
        append(std::integral_constant<int, indirect::specularLobeCounts[3]>{});
        renderCache::write(cache, [&](auto &file) {
            for (const auto &layer : layers)
                if (!renderCache::writeValues(file, layer)) return false;
            return true;
        });
    }
    const Pixels basisData{belcour::table().data(), belcour::resolution * sizeof(waltzkin::Vec3)};
    std::array<Pixels, metalLayers> integrals{};
    for (int i = 0; i < metalLayers; ++i)
        integrals[i] = {layers[metalStart + i].data(), lutPitch};
    if (!gpuDevice.staticTexture(belcour::resolution, 1, 1, DXGI_FORMAT_R32G32B32_FLOAT, &basisData, metalBasis) ||
        !gpuDevice.staticTexture(indirect::lutSize, indirect::lutSize, metalLayers, DXGI_FORMAT_R32G32B32A32_FLOAT,
                                 integrals.data(), metalIntegral))
        return false;
    const Pixels lutData{layers.front().data(), lutPitch};
    waltzkin::setGgxEnergyTable(layers.front(), indirect::lutSize);
    if (!gpuDevice.staticTexture(indirect::lutSize, indirect::lutSize, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, &lutData,
                                 brdfLut))
        return false;
    constexpr int dielectricSliceValues = 2 * indirect::lutSize * indirect::lutSize;
    constexpr UINT dielectricPitch = 2 * indirect::lutSize * sizeof(float);
    constexpr int dielectricSlices = waltzkin::dielectricAlbedoIorCount;
    const auto dielectricCache = cache.parent_path() / L"dielectric-albedo-v1.bin";
    std::vector<float> dielectric(dielectricSliceValues * dielectricSlices);
    if (!renderCache::read(dielectricCache, [&](auto &file) { return renderCache::readValues(file, dielectric); })) {
        dielectric = indirect::integrateDielectricAlbedo();
        renderCache::write(dielectricCache, [&](auto &file) { return renderCache::writeValues(file, dielectric); });
    }
    waltzkin::setDielectricAlbedoTable(dielectric, indirect::lutSize);
    std::array<Pixels, dielectricSlices> dielectricData{};
    for (int slice = 0; slice < dielectricSlices; ++slice) {
        dielectricData[slice] = {dielectric.data() + slice * dielectricSliceValues, dielectricPitch};
    }
    if (!gpuDevice.staticTexture(indirect::lutSize, indirect::lutSize, dielectricSlices, DXGI_FORMAT_R32G32_FLOAT,
                                 dielectricData.data(), dielectricAlbedoLut))
        return false;
    std::array<Pixels, lobeLayerCount> lobeData{};
    for (std::size_t i = 0; i < lobeData.size(); ++i) {
        lobeData[i] = {layers[i + 1].data(), lutPitch};
    }
    if (!gpuDevice.staticTexture(indirect::lutSize, indirect::lutSize, static_cast<UINT>(lobeData.size()),
                                 DXGI_FORMAT_R32G32B32A32_FLOAT, lobeData.data(), specularLobeLut))
        return false;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    if (!ImGui_ImplWin32_Init(controls)) {
        ImGui::DestroyContext();
        return false;
    }
    if (!initRenderer()) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    auto *controlsContext = ImGui::GetCurrentContext();
    overlayContext = ImGui::CreateContext();
    ImGui::SetCurrentContext(overlayContext);
    ImGui::GetIO().IniFilename = nullptr;
    if (!initRenderer()) {
        ImGui::DestroyContext(overlayContext);
        overlayContext = nullptr;
        ImGui::SetCurrentContext(controlsContext);
        ImGui_ImplDX12_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    ImGui::SetCurrentContext(controlsContext);
    return true;
}

bool Viewport::prepareEnvironment(const Environment &skybox, const std::filesystem::path &cache,
                                  EnvironmentTextures &textures) const
{

    EnvironmentTextures prepared;
    constexpr auto format = DXGI_FORMAT_R32G32B32_FLOAT;
    Pixels sky{skybox.data(), Environment::width * sizeof(waltzkin::Vec3)};
    if (!gpuDevice.staticTexture(Environment::width, Environment::height, 1, format, &sky, prepared.sky)) return false;
    const indirect::SourceMips indirectSource(skybox);
    constexpr UINT mipWidth = indirect::SourceMips::baseWidth;
    std::vector<Pixels> mipData;
    for (const auto &level : indirectSource.mipLevels()) {
        mipData.push_back({level.data(), static_cast<UINT>((mipWidth >> mipData.size()) * sizeof(waltzkin::Vec3))});
    }
    if (!gpuDevice.staticTexture(mipWidth, mipWidth / 2, 1, format, mipData.data(), prepared.mips,
                                 static_cast<UINT>(mipData.size())))
        return false;
    std::array<std::vector<waltzkin::Vec3>, indirect::levels> filtered;
    for (auto &layer : filtered)
        layer.resize(indirect::width * indirect::height);
    if (!renderCache::read(cache, [&](auto &file) {
            for (auto &layer : filtered)
                if (!renderCache::readValues(file, layer)) return false;
            return true;
        })) {
        filtered.front() = indirect::convolveDiffuse(skybox);
        for (int level = 1; level < indirect::levels; ++level) {
            filtered[level] =
                indirect::convolveSpecular(indirectSource, static_cast<float>(level) / (indirect::levels - 1));
        }
        renderCache::write(cache, [&](auto &file) {
            for (const auto &layer : filtered)
                if (!renderCache::writeValues(file, layer)) return false;
            return true;
        });
    }
    constexpr UINT pitch = indirect::width * sizeof(waltzkin::Vec3);
    const Pixels diffuseData{filtered.front().data(), pitch};
    if (!gpuDevice.staticTexture(indirect::width, indirect::height, 1, format, &diffuseData, prepared.diffuse))
        return false;
    Pixels specularData[indirect::levels - 1]{};
    for (int level = 1; level < indirect::levels; ++level) {
        specularData[level - 1] = {filtered[level].data(), pitch};
    }
    if (!gpuDevice.staticTexture(indirect::width, indirect::height, indirect::levels - 1, format, specularData,
                                 prepared.specular))
        return false;
    textures = std::move(prepared);
    return true;
}

void Viewport::IndexedMesh::draw(List *cmd) const
{
    geometry(cmd, vertices.Get(), sizeof(SharedVertex));
    const D3D12_INDEX_BUFFER_VIEW ib{indices->GetGPUVirtualAddress(), UINT(count * sizeof(UINT)), DXGI_FORMAT_R32_UINT};
    cmd->IASetIndexBuffer(&ib);
    cmd->DrawIndexedInstanced(count, 1, 0, 0, 0);
}

bool Viewport::setMeshes(const MeshList &sources)
{
    if (sources == cachedMeshes) return true;
    IndexedMesh next;
    size_t count = 0;
    for (const auto &source : sources)
        count += 3 * source->triangleCount();
    if (count > UINT_MAX / sizeof(SharedVertex)) return false;
    if (count) {
        waltzkin::Mesh::IndexedGeometry data;
        try {
            data.indices.reserve(count);
            data.faces.reserve(count / 3);
            unsigned firstSlot = 0;
            for (const auto &source : sources) {
                source->appendIndexed(data, firstSlot);
                firstSlot += static_cast<unsigned>(source->slots().size());
            }
        } catch (const std::bad_alloc &) {
            return false;
        }
        auto upload = [&](Resource &target, const auto &values, D3D12_RESOURCE_STATES state) {
            return gpuDevice.uploadBuffer(target, values.data(), static_cast<UINT>(values.size() * sizeof(values[0])), state);
        };
        if (!upload(next.vertices, data.vertices, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) ||
            !upload(next.indices, data.indices, D3D12_RESOURCE_STATE_INDEX_BUFFER | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) ||
            !upload(next.faces, data.faces, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)) return false;
        next.count = static_cast<UINT>(count);
        next.unique = static_cast<UINT>(data.vertices.size());
    }
    if (count && !shadowMap) {
        if (!gpuDevice.texture(shadowMap, shadowSize, shadowSize, DXGI_FORMAT_R32_TYPELESS,
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL))
            return false;
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_D32_FLOAT;
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        gpuDevice.device->CreateDepthStencilView(shadowMap.Get(), &view, dsv.cpu(1));
    }
    if (!waitIdle()) return false;
    shadowValid = false;
    if (profiler.enabled()) profiler.reset();
    cachedMeshes = sources;
    hierarchy.Reset();
    importedMesh = std::move(next);
    reflections.sample = 0;
    return true;
}

bool Viewport::updateShadow(const float (*scene)[4])
{
    using namespace DirectX;
    const auto *d = scene[1];
    if (shadowValid && d[0] == shadowDirection.x && d[1] == shadowDirection.y && d[2] == shadowDirection.z)
        return false;
    const auto light = XMVector3Normalize(XMVectorSet(d[0], d[1], d[2], 0));
    const auto axis = std::abs(d[1]) < 0.99f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(1, 0, 0, 0);
    const auto right = XMVector3Normalize(XMVector3Cross(axis, light));
    const auto up = XMVector3Cross(light, right);
    // Fit the orthographic volume to all model bounds, independent of the camera.
    XMVECTOR low = g_XMFltMax, high = XMVectorNegate(low);
    for (unsigned i = 0; i < static_cast<unsigned>(scene[sceneConstantCount - 2][0]); ++i) {
        const auto *bound = scene[3 + i];
        const auto center = XMVectorSet(bound[0], bound[1], bound[2], 0);
        const auto radius = XMVectorReplicate(bound[3]);
        low = XMVectorMin(low, center - radius);
        high = XMVectorMax(high, center + radius);
    }
    const auto pivot = (low + high) * 0.5f;
    float extent = 0;
    for (unsigned i = 0; i < static_cast<unsigned>(scene[sceneConstantCount - 2][0]); ++i) {
        const auto *bound = scene[3 + i];
        const auto center = XMVectorSet(bound[0], bound[1], bound[2], 0);
        extent = std::max(extent, XMVectorGetX(XMVector3Length(center - pivot)) + bound[3]);
    }
    extent *= 1.01f;
    XMFLOAT4 matrix[4];
    XMStoreFloat4(&matrix[0], XMVectorSetW(pivot, 1.f / extent));
    XMStoreFloat4(&matrix[1], right);
    XMStoreFloat4(&matrix[2], up);
    XMStoreFloat4(&matrix[3], XMVectorSetW(light, 2.f * extent / shadowSize));
    memcpy(projection, matrix, sizeof(matrix));
    shadowDirection = {d[0], d[1], d[2]};
    shadowValid = true;
    return true;
}
bool Viewport::begin(Window &win, ImageSize size)
{
    if (win.size != size) {
        if (!waitIdle()) return false;
        for (auto &b : win.back)
            b.Reset();
        if (FAILED(win.chain->ResizeBuffers(0, size.width, size.height, DXGI_FORMAT_UNKNOWN, 0))) return false;
        for (UINT i = 0; i < frameCount; i++) {
            if (FAILED(win.chain->GetBuffer(i, IID_PPV_ARGS(&win.back[i])))) return false;
            gpuDevice.device->CreateRenderTargetView(win.back[i].Get(), nullptr, rtv.cpu(win.base + i));
        }
        if (&win == &display) {
            if (!gpuDevice.texture(depth, size.width, size.height, DXGI_FORMAT_D32_FLOAT,
                                   D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL))
                return false;
            gpuDevice.device->CreateDepthStencilView(depth.Get(), nullptr, dsv.cpu(0));
        }
        win.size = size;
    }
    win.index = win.chain->GetCurrentBackBufferIndex();
    auto &cmd = win.frames[win.index].commands;
    if (!cmd.begin(gpuDevice.device.Get())) return false;
    transition(cmd.list.Get(), win.back[win.index].Get(), D3D12_RESOURCE_STATE_PRESENT,
               D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd.list->SetDescriptorHeaps(1, srv.heap.GetAddressOf());
    return true;
}
bool Viewport::present(Window &win, UINT interval)
{
    auto &cmd = win.frames[win.index].commands;
    transition(cmd.list.Get(), win.back[win.index].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_PRESENT);
    return cmd.submit(gpuDevice.queue.Get()) && SUCCEEDED(win.chain->Present(interval, 0));
}
bool Viewport::drawControls(int w, int h)
{
    if (w <= 0 || h <= 0) return true;
    if (!begin(settings, {w, h})) return false;
    auto *list = settings.frames[settings.index].commands.list.Get();
    const auto color = rtv.cpu(settings.base + settings.index);
    const float clear[]{.08f, .08f, .08f, 1};
    list->ClearRenderTargetView(color, clear, 0, nullptr);
    list->OMSetRenderTargets(1, &color, FALSE, nullptr);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), list);
    return present(settings, 0);
}

void Viewport::bindTextures(Frame &frame)
{
    // Hold streamed resources until this slot's fence completes.
    frame.environment = environmentTextures;
    const auto &e = frame.environment;
    ID3D12Resource *maps[]{e.sky.Get(),      frame.pathImage.Get(), e.diffuse.Get(),       e.specular.Get(),
                           brdfLut.Get(),    e.mips.Get(),          specularLobeLut.Get(), dielectricAlbedoLut.Get(),
                           metalBasis.Get(), metalIntegral.Get(),   shadowMap.Get()};
    static_assert(std::size(maps) == textureCount);
    for (UINT i = 0; i < textureCount; i++) {
        D3D12_SHADER_RESOURCE_VIEW_DESC fallback{};
        fallback.Format = i == 10 ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32G32B32A32_FLOAT;
        fallback.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        fallback.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        fallback.Texture2D.MipLevels = 1;
        gpuDevice.device->CreateShaderResourceView(maps[i], (!maps[i] || i == 10) ? &fallback : nullptr,
                                                   srv.cpu(display.index * textureCount + i));
    }
}
struct Readback {
    Resource buffer;
    UINT pitch{};
    bool save(ImageSize desc, const std::filesystem::path &path) const;
};
bool Readback::save(ImageSize desc, const std::filesystem::path &path) const
{
    void *data;
    if (!buffer || FAILED(buffer->Map(0, nullptr, &data))) return false;

    if (path.extension() != L".bmp") {
        const auto &container =
            _wcsicmp(path.extension().c_str(), L".png") == 0 ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg;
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
                   SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
                   SUCCEEDED(frame->SetSize(desc.width, desc.height)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
                   SUCCEEDED(factory->CreateBitmapFromMemory(desc.width, desc.height, GUID_WICPixelFormat32bppBGR,
                                                             pitch, pitch * desc.height, static_cast<BYTE *>(data),
                                                             &bitmap)) &&
                   SUCCEEDED(frame->WriteSource(bitmap.Get(), nullptr)) && SUCCEEDED(frame->Commit()) &&
                   SUCCEEDED(encoder->Commit());
        };
        const bool saved = encode();
        buffer->Unmap(0, nullptr);
        return saved;
    }
    const DWORD rowBytes = desc.width * 4;
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(info);
    header.bfSize = header.bfOffBits + rowBytes * desc.height;
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(desc.width);
    info.biHeight = -static_cast<LONG>(desc.height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(&header), sizeof(header));
    out.write(reinterpret_cast<const char *>(&info), sizeof(info));
    for (int y = 0; y < desc.height && out; ++y) {
        out.write(static_cast<const char *>(data) + std::size_t(y) * pitch, rowBytes);
    }
    buffer->Unmap(0, nullptr);
    out.close();
    return static_cast<bool>(out);
}
// Keep the target aspect ratio, including for portrait and ultrawide output.
static ImageSize traceGrid(ImageSize size, bool close)
{
    const int step = close ? 4 : 2;
    const ImageSize limit{1920 / step, 1080 / step};
    if (size.width > 1920 || size.height > 1080) return fitImage(size, limit);
    return {(size.width + step - 1) / step, (size.height + step - 1) / step};
}

bool Viewport::prepareHierarchy()
{
    if (hierarchy) return true;
    if (cachedMeshes.size() != 1) return false;
    const auto &nodes = cachedMeshes.front()->hierarchy();
    static_assert(sizeof(waltzkin::Mesh::Node) == 36);
    if (nodes.empty() || nodes.size() > UINT_MAX / sizeof(nodes[0])) return false;
    Resource buffer;
    if (!gpuDevice.uploadBuffer(buffer, nodes.data(), UINT(nodes.size() * sizeof(nodes[0])),
                                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)) return false;
    hierarchy = std::move(buffer);
    return true;
}

bool Viewport::prepareReflections(ImageSize size)
{
    if (size == reflections.size) return true;
    if (!waitIdle()) return false;
    Reflections next;
    next.size = size;
    if (!gpuDevice.texture(next.depth, size.width, size.height, DXGI_FORMAT_D32_FLOAT,
                            D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) return false;
    const auto capacity = traceGrid(size, false);
    for (UINT i = 0; i < 8; ++i) {
        const UINT width = i < 3 ? size.width : capacity.width;
        const UINT height = i < 3 ? size.height : capacity.height;
        if (!gpuDevice.texture(next.maps[i], width, height, (i == 1 || i == 2) ? lightFormat : halfFormat,
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET))
            return false;
    }
    auto *device = gpuDevice.device.Get();
    device->CreateDepthStencilView(next.depth.Get(), nullptr, dsv.cpu(3));
    for (UINT i = 0; i < 8; ++i)
        device->CreateRenderTargetView(next.maps[i].Get(), nullptr, rtv.cpu(outputSlot + 1 + i));
    // Two descriptor tables swap the current and previous reflection/geometry pair.
    for (UINT phase = 0; phase < 2; ++phase) {
        const UINT now = 4 + phase * 2, old = 6 - phase * 2;
        const UINT slots[]{0, 1, 2, 3, now, old, old + 1};
        for (UINT i = 0; i < 7; ++i)
            device->CreateShaderResourceView(next.maps[slots[i]].Get(), nullptr, srv.cpu(traceStart + 7 * phase + i));
    }
    reflections = std::move(next);
    return true;
}

bool Viewport::draw(int w, int h, const float (&view)[viewConstantCount], const float (*scene)[4], bool raster,
                    ImageSize renderSize, bool actualSize, const ViewportPixel *pixels, ImageSize imageSize,
                    bool upload, int accumulatingSamples, int targetSamples, const std::filesystem::path *capture,
                    bool &captured, const std::filesystem::path *imagePath, bool &imageSaved, const MetalFit *fits)
{
    benchmarkSaved = false;
    if (w <= 0 || h <= 0) return true;
    if (!begin(display, {w, h})) return false;
    auto &frame = display.frames[display.index];
    auto *list = frame.commands.list.Get();
    const auto fitted = actualSize ? renderSize : fitImage(renderSize, {w, h});
    if (profiler.enabled()) {
        const auto* spec = raster ? scene[sceneConstantCount - 1] : nullptr;
        const Profiler::Config config{
            fitted.width, fitted.height, std::min(fitted.width, w), std::min(fitted.height, h), w, h,
            raster, fits != nullptr, view[12] != 0, lightingVersion,
            raster ? static_cast<unsigned>(scene[2][3]) | (selfReflection ? (expensive ? 128u : 64u) : 0u) : 0u, spec ? static_cast<unsigned>(spec[0]) : 0u,
            spec ? static_cast<unsigned>(spec[3]) : 0u, importedMesh.unique, spec ? spec[2] : 0.f};
        profiler.begin(list, display.index, config, capture || imagePath);
    }
    if (pixels) {
        if (imageSize != sphereSize) {
            if (!gpuDevice.texture(sphere, imageSize.width, imageSize.height, DXGI_FORMAT_R32G32B32A32_FLOAT,
                                   D3D12_RESOURCE_STATE_COPY_DEST))
                return false;
            sphereSize = imageSize;
            upload = true;
        } else if (upload)
            transition(list, sphere.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        if (upload) {
            Pixels source{pixels, static_cast<UINT>(imageSize.width * sizeof(ViewportPixel))};
            if (!gpuDevice.upload(list, sphere.Get(), &source, frame.staging)) return false;
            profiler.endPass(Profiler::Upload);
        }
    }
    frame.pathImage = pixels ? sphere : Resource{};
    const bool renderShadow =
        raster && importedMesh.count && (static_cast<unsigned>(scene[2][3]) & 32u) && updateShadow(scene);
    void *mapped;
    const D3D12_RANGE empty{};
    if (FAILED(frame.constants->Map(0, &empty, &mapped))) return false;
    auto *bytes = static_cast<BYTE *>(mapped);
    memcpy(bytes, view, sizeof(view));
    if (scene) memcpy(bytes + sceneOffset, scene, sceneConstantCount * 16);
    if (fits) memcpy(bytes + metalOffset, fits, maxSpheres * sizeof(MetalFit));
    memcpy(bytes + shadowOffset, projection, sizeof(projection));
    frame.constants->Unmap(0, nullptr);
    list->SetGraphicsRootSignature(root.Get());
    auto address = frame.constants->GetGPUVirtualAddress();
    list->SetGraphicsRootConstantBufferView(0, address);
    list->SetGraphicsRootConstantBufferView(1, address + sceneOffset);
    list->SetGraphicsRootConstantBufferView(2, address + metalOffset);
    list->SetGraphicsRootConstantBufferView(3, address + shadowOffset);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (renderShadow) {
        auto handle = dsv.cpu(1);
        transition(list, shadowMap.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        list->OMSetRenderTargets(0, nullptr, FALSE, &handle);
        list->ClearDepthStencilView(handle, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        area(list, {0, 0, shadowSize, shadowSize, 0, 1}, {shadowSize, shadowSize});
        list->SetPipelineState(shadow.Get());
        importedMesh.draw(list);
        transition(list, shadowMap.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        profiler.endPass(Profiler::Shadow);
    }
    bindTextures(frame);
    list->SetGraphicsRootDescriptorTable(4, srv.gpu(display.index * textureCount));
    const D3D12_VIEWPORT viewport{
        float((w - fitted.width) / 2), float((h - fitted.height) / 2), float(fitted.width), float(fitted.height), 0, 1};
    enum class Pass { Schlick, Belcour, Depth, Solid, Ssr };
    auto &maps = reflections.maps;
    if (selfReflection && !benchmarkRequested && !prepareReflections(renderSize)) selfReflection = false;
    if (selfReflection && expensive && !benchmarkRequested && !prepareHierarchy()) selfReflection = false;
    const bool liveSSR = selfReflection && !benchmarkRequested;
    if (!liveSSR) reflections.sample = 0;
    if (liveSSR) {
        float material[20];
        memcpy(material, scene[3 + maxSpheres], 16);
        memcpy(material + 4, scene[3 + 2 * maxSpheres], 16);
        memcpy(material + 8, scene[sceneConstantCount - 5], 3 * 16);
        const bool shadows = (UINT(scene[2][3]) & 32u) != 0;
        if (reflections.expensive != expensive || reflections.lighting != lightingVersion || shadows != reflections.shadows ||
            memcmp(material, reflections.material, sizeof(material))) reflections.sample = 0;
        memcpy(reflections.material, material, sizeof(material));
        reflections.lighting = lightingVersion;
        reflections.expensive = expensive;
        reflections.shadows = shadows;
        const auto *last = reflections.lastView;
        if (!reflections.sample || memcmp(last + 1, scene[0], 12) || memcmp(last + 4, view, 16) ||
            memcmp(last + 8, view + 13, 8))
            reflections.stableFrames = 0;
        else if (reflections.stableFrames < 48)
            ++reflections.stableFrames;
    }
    const float *currentView = view;
    const float *currentEye = scene ? scene[0] : nullptr;
    enum class Stream { Original, Expanded, Indexed, Clustered };
    IndexedMesh clustered;
    const Stream standard = importedMesh.count ? Stream::Indexed : Stream::Original;
    Resource comparison; // Only the index benchmarks need a non-indexed baseline.
    auto renderScene = [&](List* cmd, UINT slot, UINT depthSlot, D3D12_VIEWPORT vp, ImageSize size,
                           bool showOutline, Pass pass, Stream stream, auto afterBackground) {
        auto color = rtv.cpu(slot);
        const float black[4]{};
        cmd->ClearRenderTargetView(color, black, 0, nullptr);
        cmd->OMSetRenderTargets(1, &color, FALSE, nullptr);
        area(cmd, vp, size);
        cmd->SetPipelineState(background.Get());
        cmd->DrawInstanced(3, 1, 0, 0);
        afterBackground();
        if (raster) {
            auto z = dsv.cpu(pass == Pass::Ssr ? 3 : depthSlot);
            cmd->ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
            if (pass == Pass::Ssr) {
                const auto rt = D3D12_RESOURCE_STATE_RENDER_TARGET;
                const auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                auto target = [&](UINT i) { return rtv.cpu(outputSlot + 1 + i); };
                // Bound the ray count on close-ups. Keep the allocation stable across changes.
                const auto *bounds = scene[3];
                const float dx = currentEye[0] - bounds[0], dy = currentEye[1] - bounds[1],
                            dz = currentEye[2] - bounds[2];
                const float coverage =
                    bounds[3] / std::max(.0001f, currentView[14] * std::sqrt(dx * dx + dy * dy + dz * dz));
                const bool meshTrace = expensive && liveSSR;
                const auto grid = traceGrid(renderSize, !meshTrace && coverage > 1.2f);
                if (grid != reflections.grid) reflections.sample = 0;
                reflections.grid = grid;
                const UINT phase = reflections.sample & 1;
                cmd->SetGraphicsRootDescriptorTable(6, srv.gpu(traceStart + 7 * phase));
                auto *constants = reflections.lastView;
                memcpy(constants, &reflections.sample, sizeof(UINT));
                constants[10] = float(renderSize.width);
                constants[11] = float(renderSize.height);
                constants[12] = float(grid.width);
                constants[13] = float(grid.height);
                cmd->SetGraphicsRoot32BitConstants(7, 14, constants, 0);
                memcpy(constants + 1, currentEye, 12);
                memcpy(constants + 4, currentView, 16);
                memcpy(constants + 8, currentView + 13, 8);
                ++reflections.sample;
                area(cmd, {0, 0, float(renderSize.width), float(renderSize.height), 0, 1}, renderSize);
                for (UINT i = 0; i < 3; ++i)
                    transition(cmd, maps[i].Get(), read, rt);
                auto first = target(0);
                cmd->ClearRenderTargetView(first, black, 0, nullptr);
                cmd->OMSetRenderTargets(3, &first, TRUE, &z);
                cmd->SetPipelineState(gbuffer.Get());
                cmd->SetGraphicsRootShaderResourceView(5, importedMesh.faces->GetGPUVirtualAddress());
                importedMesh.draw(cmd);
                for (UINT i = 0; i < 3; ++i)
                    transition(cmd, maps[i].Get(), rt, read);
                area(cmd, {0, 0, float(grid.width), float(grid.height), 0, 1}, grid);
                const UINT now = 4 + phase * 2;
                transition(cmd, maps[3].Get(), read, rt);
                auto dest = target(3);
                cmd->OMSetRenderTargets(1, &dest, FALSE, nullptr);
                if (meshTrace) {
                    cmd->SetGraphicsRootShaderResourceView(8, hierarchy->GetGPUVirtualAddress());
                    cmd->SetGraphicsRootShaderResourceView(9, importedMesh.indices->GetGPUVirtualAddress());
                    cmd->SetGraphicsRootShaderResourceView(10, importedMesh.vertices->GetGPUVirtualAddress());
                }
                cmd->SetPipelineState(meshTrace ? traceMesh.Get() : trace.Get());
                cmd->DrawInstanced(3, 1, 0, 0);
                transition(cmd, maps[3].Get(), rt, read);
                transition(cmd, maps[now].Get(), read, rt);
                transition(cmd, maps[now + 1].Get(), read, rt);
                dest = target(now);
                cmd->OMSetRenderTargets(2, &dest, TRUE, nullptr);
                cmd->SetPipelineState(smooth.Get());
                cmd->DrawInstanced(3, 1, 0, 0);
                transition(cmd, maps[now].Get(), rt, read);
                transition(cmd, maps[now + 1].Get(), rt, read);
                area(cmd, vp, size);
                cmd->OMSetRenderTargets(1, &color, FALSE, nullptr);
                cmd->SetPipelineState(composite.Get());
                cmd->DrawInstanced(3, 1, 0, 0);
            } else {
                if (pass == Pass::Depth)
                    cmd->OMSetRenderTargets(0, nullptr, FALSE, &z);
                else
                    cmd->OMSetRenderTargets(1, &color, FALSE, &z);
                if (stream != Stream::Original) {
                    const auto &pipeline = pass == Pass::Depth   ? sharedDepth
                                           : pass == Pass::Solid ? sharedSolid
                                                                 : sharedLit[pass == Pass::Belcour];
                    cmd->SetPipelineState(pipeline.Get());
                    const auto &model = stream == Stream::Clustered ? clustered : importedMesh;
                    cmd->SetGraphicsRootShaderResourceView(5, model.faces->GetGPUVirtualAddress());
                    if (stream != Stream::Expanded)
                        model.draw(cmd);
                    else {
                        geometry(cmd, comparison.Get(), sizeof(SharedVertex));
                        cmd->DrawInstanced(importedMesh.count, 1, 0, 0);
                    }
                } else if (importedMesh.count) {
                    cmd->SetPipelineState((pass == Pass::Depth   ? depthOnly[1]
                                           : pass == Pass::Solid ? solid[1]
                                                                 : legacyLit)
                                              .Get());
                    geometry(cmd, comparison.Get(), sizeof(waltzkin::Mesh::RasterVertex));
                    cmd->DrawInstanced(importedMesh.count, 1, 0, 0);
                } else {
                    cmd->SetPipelineState((pass == Pass::Depth   ? depthOnly[0]
                                           : pass == Pass::Solid ? solid[0]
                                                                 : balls[pass == Pass::Belcour])
                                              .Get());
                    geometry(cmd, mesh.Get(), sizeof(waltzkin::Vec3));
                    cmd->DrawInstanced(meshVertexCount, static_cast<UINT>(scene[sceneConstantCount - 2][0]), 0, 0);
                }
                cmd->OMSetRenderTargets(1, &color, FALSE, nullptr);
            }
            profiler.endPass(Profiler::Opaque);
        }
        if (showOutline && scene && scene[0][3] >= 0) {
            cmd->SetPipelineState(outline.Get());
            cmd->DrawInstanced(3, 1, 0, 0);
            profiler.endPass(Profiler::Outline);
        }
    };
    auto drawScene = [&](UINT slot, UINT depthSlot, D3D12_VIEWPORT vp, ImageSize size, bool showOutline) {
        renderScene(list, slot, depthSlot, vp, size, showOutline, liveSSR ? Pass::Ssr : fits ? Pass::Belcour : Pass::Schlick,
                    standard, [&] { profiler.endPass(Profiler::Background); });
    };
    Resource output, outputDepth;
    Readback image, snapshot;
    if (imagePath &&
        gpuDevice.texture(output, renderSize.width, renderSize.height, colorFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                          D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) &&
        (!raster || gpuDevice.texture(outputDepth, renderSize.width, renderSize.height, DXGI_FORMAT_D32_FLOAT,
                                      D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL))) {
        gpuDevice.device->CreateRenderTargetView(output.Get(), nullptr, rtv.cpu(outputSlot));
        if (raster) gpuDevice.device->CreateDepthStencilView(outputDepth.Get(), nullptr, dsv.cpu(2));
        drawScene(outputSlot, 2, {0, 0, float(renderSize.width), float(renderSize.height), 0, 1}, renderSize, false);
        gpuDevice.readback(list, output.Get(), image.buffer, image.pitch);
    }
    drawScene(display.index, 0, viewport, {w, h}, true);
    if (capture) gpuDevice.readback(list, display.back[display.index].Get(), snapshot.buffer, snapshot.pitch);

    if (targetSamples > 0) {
        auto *controlsContext = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(overlayContext);
        ImGui::GetIO().DisplaySize = ImVec2(static_cast<float>(w), static_cast<float>(h));
        ImGui_ImplDX12_NewFrame();
        ImGui::NewFrame();
        char samples[40];
        std::snprintf(samples, sizeof(samples), "%4d / %d spp", accumulatingSamples, targetSamples);
        const float left = std::max(0.0f, viewport.TopLeftX);
        const float right = std::min(static_cast<float>(w), viewport.TopLeftX + viewport.Width);
        const float top = std::max(0.0f, viewport.TopLeftY);
        const float badgeWidth = std::min(240.0f, std::max(1.0f, right - left - 20.0f));
        const ImVec2 minimum(right - badgeWidth - 10.0f, top + 10.0f);
        const auto &style = ImGui::GetStyle();
        const float lineHeight = ImGui::GetTextLineHeight();
        const float barHeight = ImGui::GetFrameHeight();
        const ImVec2 maximum(minimum.x + badgeWidth, minimum.y + lineHeight + barHeight + 16.0f);
        const float textX = minimum.x + 8.0f;
        const float barY = minimum.y + lineHeight + 10.0f;
        const float countX = maximum.x - 8.0f - ImGui::CalcTextSize(samples).x;
        const float barWidth = std::max(0.0f, countX - style.ItemSpacing.x - textX);
        const float progressWidth =
            barWidth * std::clamp(static_cast<float>(accumulatingSamples) / targetSamples, 0.0f, 1.0f);
        const auto progressColor = ImGui::GetColorU32(ImVec4(1.0f, 0.43f, 0.35f, 1.0f));
        auto *overlay = ImGui::GetForegroundDrawList();
        overlay->PushClipRect(minimum, maximum, true);
        overlay->AddRectFilled(minimum, maximum, IM_COL32(12, 16, 23, 224), 4.0f);
        overlay->AddCircleFilled(ImVec2(textX + 4.0f, minimum.y + 6.0f + lineHeight * 0.5f), 4.0f, progressColor);
        overlay->AddText(ImVec2(textX + 8.0f + style.ItemSpacing.x, minimum.y + 6.0f), progressColor, "Accumulating");
        overlay->AddRectFilled(ImVec2(textX, barY), ImVec2(textX + barWidth, barY + barHeight),
                               ImGui::GetColorU32(ImGuiCol_FrameBg));
        if (progressWidth > 0.0f) {
            overlay->AddRectFilled(ImVec2(textX, barY), ImVec2(textX + progressWidth, barY + barHeight), progressColor);
        }
        overlay->AddText(ImVec2(countX, barY + style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), samples);
        overlay->PopClipRect();
        ImGui::Render();
        ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), list);
        ImGui::SetCurrentContext(controlsContext);
        profiler.endPass(Profiler::Overlay);
    }
    profiler.resolve();
    if (!present(display, 1)) return false;
    if ((capture || imagePath) && !frame.commands.wait()) return false;
    if (benchmarkRequested && raster && !profiler.enabled() && !capture && !imagePath) {
        // The normal draw has populated the shadow cache and candidate constants.
        // IndexShared compares identical layouts and shaders, varying only vertex reuse.
        const bool settingsPair = benchmarkMode == Benchmark::Settings;
        struct Pair {
            const char* mode;
            Pass a, b;
            Stream first, second;
        };
        const Pair pairs[]{
            {"settings", Pass::Schlick, fits ? Pass::Belcour : Pass::Schlick, standard, standard},
            {"depth", Pass::Schlick, Pass::Depth, standard, standard},
            {"solid", Pass::Schlick, Pass::Solid, standard, standard},
            {"depth-solid", Pass::Depth, Pass::Solid, standard, standard},
            {"index", Pass::Schlick, Pass::Schlick, Stream::Original, Stream::Indexed},
            {"index-depth", Pass::Depth, Pass::Depth, Stream::Original, Stream::Indexed},
            {"index-solid", Pass::Solid, Pass::Solid, Stream::Original, Stream::Indexed},
            {"index-shared", Pass::Schlick, Pass::Schlick, Stream::Expanded, Stream::Indexed},
            {"cluster", Pass::Schlick, Pass::Schlick, Stream::Indexed, Stream::Clustered},
            {"cluster-depth", Pass::Depth, Pass::Depth, Stream::Indexed, Stream::Clustered},
            {"ssr", Pass::Schlick, Pass::Ssr, standard, standard},
            {"ssr-orbit", Pass::Schlick, Pass::Ssr, standard, standard},
        };
        const Pair &pair = pairs[static_cast<size_t>(benchmarkMode)];
        const bool compareIndex = pair.first != pair.second;
        const bool reorder = pair.second == Stream::Clustered;
        if (reorder) {
            if (!importedMesh.count) return true;
            try {
                waltzkin::Mesh::IndexedGeometry data;
                unsigned slot = 0;
                for (const auto &source : cachedMeshes) {
                    source->appendIndexed(data, slot);
                    slot += static_cast<unsigned>(source->slots().size());
                }
                data.clusterTriangles();
                clustered = importedMesh;
                if (!gpuDevice.uploadBuffer(clustered.indices, data.indices.data(), UINT(data.indices.size() * sizeof(UINT)),
                                            D3D12_RESOURCE_STATE_INDEX_BUFFER) ||
                    !gpuDevice.uploadBuffer(clustered.faces, data.faces.data(), UINT(data.faces.size() * sizeof(waltzkin::Vec3)),
                                            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)) return true;
            } catch (const std::bad_alloc &) {
                return true;
            }
        } else if (compareIndex) {
            using Vertex = waltzkin::Mesh::RasterVertex;
            if (!importedMesh.count || importedMesh.count > UINT_MAX / sizeof(Vertex)) return true;
            try {
                std::vector<Vertex> corners;
                corners.reserve(importedMesh.count);
                unsigned slot = 0;
                for (const auto &source : cachedMeshes) {
                    source->appendRasterVertices(corners, slot);
                    slot += static_cast<unsigned>(source->slots().size());
                }
                auto uploadComparison = [&](const auto &data) {
                    return gpuDevice.uploadBuffer(comparison, data.data(), UINT(data.size() * sizeof(data[0])),
                                                  D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
                };
                if (pair.first == Stream::Expanded) {
                    std::vector<SharedVertex> expanded;
                    expanded.reserve(corners.size());
                    for (const auto &v : corners) expanded.push_back({v.position, v.normal, v.slot});
                    if (!uploadComparison(expanded)) return true;
                } else if (!uploadComparison(corners)) return true;
            } catch (const std::bad_alloc &) {
                return true;
            }
        }
        if (!frame.commands.wait()) return false;
        const bool orbit = benchmarkMode == Benchmark::SsrOrbit;
        if (pair.b == Pass::Ssr) {
            if (!importedMesh.count || scene[sceneConstantCount-2][0] != 1 || scene[3+maxSpheres][3] != 1 ||
                (UINT(scene[2][3]) & 15u) != 15u || scene[1][3] != 7) return true;
            if (!prepareReflections(renderSize)) return false;
            reflections.sample = 0;
        }
        Resource baseline;
        if (gpuDevice.buffer(baseline, alignConstant(sceneConstantCount * 16), D3D12_HEAP_TYPE_UPLOAD) &&
            gpuDevice.texture(output, renderSize.width, renderSize.height, colorFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                              D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) &&
            gpuDevice.texture(outputDepth, renderSize.width, renderSize.height, DXGI_FORMAT_D32_FLOAT,
                              D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) &&
            SUCCEEDED(baseline->Map(0, &empty, &mapped))) {
            memcpy(mapped, scene, sceneConstantCount * 16);
            memset(static_cast<BYTE*>(mapped) + (sceneConstantCount - 1) * 16, 0, 2 * sizeof(float));
            baseline->Unmap(0, nullptr);
            gpuDevice.device->CreateRenderTargetView(output.Get(), nullptr, rtv.cpu(outputSlot));
            gpuDevice.device->CreateDepthStencilView(outputDepth.Get(), nullptr, dsv.cpu(2));
            std::ofstream csv(benchmarkPath);
            // A and B follow the same sinusoidal orbit. Each pair uses its own immutable constants.
            Resource trajectory;
            constexpr UINT poses = 120;
            const UINT stride = sceneOffset + alignConstant(sceneConstantCount * 16);
            float cameras[poses][viewConstantCount + 3]{};
            if (orbit) {
                if (!gpuDevice.buffer(trajectory, stride * poses, D3D12_HEAP_TYPE_UPLOAD) ||
                    FAILED(trajectory->Map(0, &empty, &mapped)))
                    return false;
                for (UINT i = 0; i < poses; ++i) {
                    const float angle = .174532925f * std::sin(i * 6.2831853f / poses);
                    const float sn = std::sin(angle), cs = std::cos(angle);
                    auto *cam = cameras[i];
                    memcpy(cam, view, sizeof(view));
                    cam[0] = cs * view[0] + sn * view[1];
                    cam[1] = cs * view[1] - sn * view[0];
                    cam[16] = cs * scene[0][0] + sn * scene[0][2];
                    cam[17] = scene[0][1];
                    cam[18] = cs * scene[0][2] - sn * scene[0][0];
                    auto *dst = static_cast<BYTE *>(mapped) + stride * i;
                    memcpy(dst, cam, sizeof(view));
                    memcpy(dst + sceneOffset, scene, sceneConstantCount * 16);
                    memcpy(dst + sceneOffset, cam + 16, 12);
                    memset(dst + sceneOffset + (sceneConstantCount - 1) * 16, 0, 8);
                }
                trajectory->Unmap(0,nullptr);
            }
            UINT draws = 0;
            auto draw = [&](List* cmd, bool candidate, auto mark) {
                const UINT pose = (draws++ / 2) % poses;
                cmd->SetDescriptorHeaps(1, srv.heap.GetAddressOf());
                cmd->SetGraphicsRootSignature(root.Get());
                cmd->SetGraphicsRootConstantBufferView(0, address);
                cmd->SetGraphicsRootConstantBufferView(1, candidate && settingsPair ? address + sceneOffset : baseline->GetGPUVirtualAddress());
                if (orbit) {
                    currentView = cameras[pose];
                    currentEye = cameras[pose]+16;
                    const auto gpu = trajectory->GetGPUVirtualAddress()+stride*pose;
                    cmd->SetGraphicsRootConstantBufferView(0,gpu);
                    cmd->SetGraphicsRootConstantBufferView(1,gpu+sceneOffset);
                }
                cmd->SetGraphicsRootConstantBufferView(2, address + metalOffset);
                cmd->SetGraphicsRootConstantBufferView(3, address + shadowOffset);
                cmd->SetGraphicsRootDescriptorTable(4, srv.gpu(display.index * textureCount));
                cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                renderScene(cmd, outputSlot, 2, {0, 0, float(renderSize.width), float(renderSize.height), 0, 1},
                            renderSize, false, candidate ? pair.b : pair.a, candidate ? pair.second : pair.first, mark);
            };
            UINT changed = 0, maxError = 0, targets = 0;
            if ((compareIndex || pair.b == Pass::Ssr) && pair.b != Pass::Depth) {
                // Compare the two BGRA8 images outside the measured draws.
                Commands check;
                Readback images[2], surface;
                if (!check.begin(gpuDevice.device.Get())) return false;
                for (int i = 0; i < 2; ++i) {
                    draw(check.list.Get(), i != 0, [] {});
                    if (!gpuDevice.readback(check.list.Get(), output.Get(), images[i].buffer, images[i].pitch))
                        return false;
                }
                if (pair.b == Pass::Ssr) {
                    const auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                    const auto rt = D3D12_RESOURCE_STATE_RENDER_TARGET;
                    transition(check.list.Get(), maps[0].Get(), read, rt);
                    if (!gpuDevice.readback(check.list.Get(), maps[0].Get(), surface.buffer, surface.pitch))
                        return false;
                    transition(check.list.Get(), maps[0].Get(), rt, read);
                }
                if (!check.submit(gpuDevice.queue.Get()) || !check.wait()) return false;
                if (pair.b == Pass::Ssr) {
                    void *raw{};
                    if (FAILED(surface.buffer->Map(0, nullptr, &raw))) return false;
                    const auto grid = reflections.grid;
                    for (int j = 0; j < grid.height; ++j) {
                        const int y = (2 * j + 1) * renderSize.height / (2 * grid.height);
                        auto *row = reinterpret_cast<const uint16_t *>(static_cast<BYTE *>(raw) + surface.pitch * y);
                        for (int i = 0; i < grid.width; ++i) {
                            const int x = (2 * i + 1) * renderSize.width / (2 * grid.width);
                            targets += row[x * 4 + 3] != 0;
                        }
                    }
                    surface.buffer->Unmap(0, &empty);
                }
                void *a{}, *b{};
                if (FAILED(images[0].buffer->Map(0, nullptr, &a))) return false;
                if (FAILED(images[1].buffer->Map(0, nullptr, &b))) {
                    images[0].buffer->Unmap(0, &empty);
                    return false;
                }
                for (int y = 0; y < renderSize.height; ++y) {
                    auto *lhs = static_cast<BYTE*>(a) + y * images[0].pitch;
                    auto *rhs = static_cast<BYTE*>(b) + y * images[1].pitch;
                    for (int x = 0; x < renderSize.width * 4; x += 4) {
                        if (!memcmp(lhs + x, rhs + x, 4)) continue;
                        ++changed;
                        for (int k = x; k < x + 4; ++k)
                            maxError = std::max(maxError, UINT(std::abs(lhs[k] - rhs[k])));
                    }
                }
                for (auto &img : images) img.buffer->Unmap(0, &empty);
            }
            draws = 0;
            reflections.sample = 0;
            benchmarkSaved = (pair.b == Pass::Ssr || reorder || !changed) && csv &&
                gpu::benchmark(gpuDevice, csv, pair.mode, draw, importedMesh.unique, changed, maxError, targets);
            reflections.sample = reflections.stableFrames = 0;
            csv.close();
            benchmarkSaved = benchmarkSaved && !csv.fail();
        }
    }
    captured = capture && snapshot.save({w, h}, *capture);
    imageSaved = imagePath && image.save(renderSize, *imagePath);
    return true;
}
