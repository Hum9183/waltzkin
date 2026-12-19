#pragma once
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include "gpu_profiler.h"

#include "environment.h"
#include "mesh.h"

struct ImGuiContext;

struct ViewportPixel {
    float red, green, blue, alpha;
};

struct ImageSize {
    int width;
    int height;
    bool operator==(ImageSize other) const
    {
        return width == other.width && height == other.height;
    }
    bool operator!=(ImageSize other) const
    {
        return !(*this == other);
    }
};

inline ImageSize fitImage(ImageSize image, ImageSize bounds)
{
    const double scale =
        (std::min)(static_cast<double>(bounds.width) / image.width, static_cast<double>(bounds.height) / image.height);
    return {(std::max)(1, static_cast<int>(image.width * scale)),
            (std::max)(1, static_cast<int>(image.height * scale))};
}

class Viewport
{
  public:
    static constexpr unsigned viewConstantCount = 16;
    static constexpr unsigned maxSpheres = 64;
    static constexpr unsigned sceneConstantCount = 8 + 3 * maxSpheres;
    struct MetalFit {
        float channel[3][4]{}; // RGB rows: three basis weights and cosine-weighted mean.
    };
    struct EnvironmentTextures {
        gpu::Resource sky, diffuse, specular, mips;
    };
    bool initialize(HWND window, HWND controls, const std::filesystem::path &shader);
    ~Viewport();
    using MeshList = std::vector<std::shared_ptr<const waltzkin::Mesh>>;
    bool setMeshes(const MeshList &sources);
    bool drawControls(int width, int height);
    bool prepareEnvironment(const Environment &skybox, const std::filesystem::path &cache,
                            EnvironmentTextures &textures) const;
    void setEnvironment(const EnvironmentTextures &textures)
    {
        environmentTextures = textures;
        ++lightingVersion;
    }
    bool draw(int width, int height, const float (&view)[viewConstantCount], const float (*scene)[4], bool raster,
              ImageSize renderSize, bool actualSize, const ViewportPixel *pixels, ImageSize imageSize, bool upload,
              int accumulatingSamples, int targetSamples, const std::filesystem::path *capture, bool &captured,
              const std::filesystem::path *imagePath, bool &imageSaved, const MetalFit *fits);

    void shutdownUI();
    gpu::Profiler profiler;
    enum class Benchmark { Settings, Depth, Solid, DepthSolid, Index, IndexDepth, IndexSolid, IndexShared, Cluster, ClusterDepth, Ssr, SsrOrbit };
    Benchmark benchmarkMode = Benchmark::Settings;
    bool selfReflection = false, expensive = false;
    ImageSize reflectionGrid() const { return selfReflection ? reflections.grid : ImageSize{}; }
    bool accumulatingReflections() const { return selfReflection && reflections.stableFrames < 48; }
    bool benchmarkRequested = false;
    bool benchmarkSaved = false;

  private:
    using Resource = gpu::Resource;
    using Pipeline = gpu::Ptr<ID3D12PipelineState>;
    struct Frame {
        gpu::Commands commands;
        Resource constants, staging;
        Resource pathImage;
        EnvironmentTextures environment;
    };
    struct Window {
        gpu::Ptr<IDXGISwapChain3> chain;
        Resource back[gpu::frameCount];
        Frame frames[gpu::frameCount];
        ImageSize size{};
        UINT base{};
        UINT index{};
    };
    gpu::Device gpuDevice;
    std::filesystem::path debugLog, benchmarkPath;
    Window display, settings;
    gpu::Heap rtv, dsv, srv;
    std::vector<UINT> freeDescriptors;
    ImGuiContext *overlayContext = nullptr;
    bool initRenderer();
    bool begin(Window &, ImageSize);
    bool present(Window &, UINT);
    bool waitIdle() const;
    bool initPipelines(const std::filesystem::path &);
    gpu::Ptr<ID3D12RootSignature> root;
    struct IndexedMesh {
        Resource vertices, indices, faces;
        UINT count{}, unique{};
        void draw(gpu::List *) const;
    } importedMesh;
    struct Reflections {
        Resource maps[8], depth;
        ImageSize size{};
        UINT sample{}, lighting{}, stableFrames{};
        float lastView[14]{};
        ImageSize grid{};
        float material[20]{};
        bool shadows{}, expensive{};
    } reflections;
    bool prepareReflections(ImageSize);
    bool prepareHierarchy();
    Resource hierarchy;
    Pipeline gbuffer, trace, traceMesh, smooth, composite;
    Pipeline sharedLit[2], sharedDepth, sharedSolid;
    Pipeline depthOnly[2], solid[2];
    Pipeline background, outline, shadow, balls[2], legacyLit;
    Resource mesh, depth, shadowMap, sphere;
    Resource brdfLut, dielectricAlbedoLut, specularLobeLut, metalBasis, metalIntegral;
    UINT meshVertexCount{};
    MeshList cachedMeshes;
    EnvironmentTextures environmentTextures;
    unsigned lightingVersion{};
    ImageSize sphereSize{};
    static constexpr UINT shadowSize = 2048;
    bool shadowValid = false;
    waltzkin::Vec3 shadowDirection{};
    float projection[16]{};
    bool updateShadow(const float (*scene)[4]);
    void bindTextures(Frame &);
};
