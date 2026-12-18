#pragma once

#include "gpu.h"
#include <array>
#include <ostream>

namespace gpu {
class Profiler {
public:
    enum Pass : UINT { Upload, Shadow, Background, Opaque, Outline, Overlay, Total, Count };
    static constexpr UINT capacity = 120;
    static constexpr const char* names[Count] = {
        "Upload", "Shadow Map", "Background", "Opaque", "Outline", "Overlay", "Viewport"
    };
    struct Stats {
        unsigned samples{};
        double median{}, p95{};
    };
    struct Config {
        int width{}, height{}, visibleWidth{}, visibleHeight{}, targetWidth{}, targetHeight{};
        bool raster{}, belcour{}, skybox{};
        unsigned lighting{}, mask{}, mode{}, lobes{}, meshVertices{};
        float mipBias{};
        bool operator==(const Config&) const;
    };

    bool init(const Device&);
    bool available() const { return frequency != 0; }
    bool enabled() const { return active; }
    void enable(bool);
    void reset();
    const Config& config() const { return current; }
    UINT size() const { return length; }
    Stats stats(Pass) const;
    void report(std::ostream&) const;
    void csv(std::ostream&) const;

    // Call after the existing back buffer fence has completed.
    void begin(List*, UINT slot, const Config&, bool skip);
    void endPass(Pass);
    void resolve();

private:
    static constexpr UINT maxQueries = Total + 1;
    struct Slot {
        Resource readback;
        UINT queries{};
        std::array<Pass, Total> passes{};
    };
    struct Sample {
        std::array<double, Count> ms{};
        unsigned mask{};
    };
    void collect(Slot&);
    UINT64 frequency{};
    Ptr<ID3D12QueryHeap> heap;
    Slot slots[frameCount];
    UINT index{};
    List* recording{};
    bool active{};
    Config current{};
    Sample history[capacity]{};
    UINT length{}, next{};
};
} // namespace gpu
