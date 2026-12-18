#include "gpu_profiler.h"

#include <algorithm>
#include <iomanip>
#include <cstring>
#include <cassert>
#include <tuple>

namespace gpu {
bool Profiler::Config::operator==(const Config& other) const
{
    const auto key = [](const Config& c) {
        return std::tie(c.width, c.height, c.visibleWidth, c.visibleHeight, c.targetWidth, c.targetHeight,
                        c.raster, c.belcour, c.skybox, c.lighting, c.mask, c.mode, c.lobes, c.meshVertices, c.mipBias);
    };
    return key(*this) == key(other);
}

bool Profiler::init(const Device& device)
{
    D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, maxQueries * frameCount};
    if (FAILED(device.device->CreateQueryHeap(&desc, IID_PPV_ARGS(&heap)))) return false;
    for (auto& slot : slots) {
        if (!device.buffer(slot.readback, maxQueries * sizeof(UINT64), D3D12_HEAP_TYPE_READBACK)) return false;
    }
    UINT64 hz{};
    if (FAILED(device.queue->GetTimestampFrequency(&hz)) || !hz) return false;
    frequency = hz;
    return true;
}

void Profiler::reset()
{
    next = length = 0;
    for (auto& slot : slots) slot.queries = 0;
}

void Profiler::enable(bool on)
{
    if (on && !active) reset();
    active = on && available();
}

void Profiler::collect(Slot& slot)
{
    const UINT count = slot.queries;
    slot.queries = 0;
    if (count < 2) return;
    const D3D12_RANGE range{0, count * sizeof(UINT64)};
    void* mapped{};
    if (FAILED(slot.readback->Map(0, &range, &mapped))) return;
    UINT64 ticks[maxQueries];
    std::memcpy(ticks, mapped, range.End);
    const D3D12_RANGE noWrite{};
    slot.readback->Unmap(0, &noWrite);
    if (!std::is_sorted(ticks, ticks + count)) return;

    Sample sample{};
    const double scale = 1000.0 / frequency;
    for (UINT i = 1; i < count; ++i) {
        const Pass pass = slot.passes[i - 1];
        sample.mask |= 1u << pass;
        sample.ms[pass] = (ticks[i] - ticks[i - 1]) * scale;
    }
    sample.mask |= 1u << Total;
    sample.ms[Total] = (ticks[count - 1] - ticks[0]) * scale;
    history[next] = sample;
    next = (next + 1) % capacity;
    length = std::min(length + 1, capacity);
}

void Profiler::begin(List* list, UINT slot, const Config& config, bool skip)
{
    recording = nullptr;
    if (!active) return;
    if (!(config == current)) {
        reset();
        current = config;
    }
    index = slot;
    collect(slots[index]);
    if (skip) return;
    recording = list;
    recording->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index * maxQueries);
    slots[index].queries = 1;
}

void Profiler::endPass(Pass pass)
{
    if (!recording) return;
    auto& slot = slots[index];
    assert(slot.queries < maxQueries);
    slot.passes[slot.queries - 1] = pass;
    recording->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index * maxQueries + slot.queries++);
}

void Profiler::resolve()
{
    if (!recording) return;
    const auto& slot = slots[index];
    recording->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index * maxQueries, slot.queries,
                                slot.readback.Get(), 0);
    recording = nullptr;
}

Profiler::Stats Profiler::stats(Pass pass) const
{
    double values[capacity];
    unsigned n = 0;
    for (UINT i = 0; i < length; ++i) {
        if (history[i].mask & (1u << pass)) values[n++] = history[i].ms[pass];
    }
    if (!n) return {};
    std::sort(values, values + n);
    return {n, (values[(n - 1) / 2] + values[n / 2]) * 0.5, values[(95 * n - 1) / 100]};
}

static constexpr const char* keys[Profiler::Count] = {
    "upload", "shadow", "background", "opaque", "outline", "overlay", "viewport"
};

void Profiler::report(std::ostream& out) const
{
    out << " gpuActive=" << active << " gpuFrames=" << length << " gpuHz=" << frequency;
    if (!length) return;
    out << " gpuMode=" << (current.raster ? "raster" : "path")
        << " gpuViewport=" << current.width << 'x' << current.height
        << " gpuVisible=" << current.visibleWidth << 'x' << current.visibleHeight;
    for (UINT p = 0; p < Count; ++p) {
        auto s = stats(static_cast<Pass>(p));
        out << ' ' << keys[p] << "Count=" << s.samples;
        if (s.samples) out << ' ' << keys[p] << "P50ms=" << s.median << ' ' << keys[p] << "P95ms=" << s.p95;
    }
}

void Profiler::csv(std::ostream& out) const
{
    out << "frame,mode,width,height,visible_width,visible_height";
    for (auto key : keys) out << ',' << key << "_ms";
    out << '\n' << std::setprecision(12);
    for (UINT i = 0; i < length; ++i) {
        const auto& sample = history[(next + capacity - length + i) % capacity];
        out << i + 1 << ',' << (current.raster ? "raster" : "path") << ',' << current.width << ',' << current.height
            << ',' << current.visibleWidth << ',' << current.visibleHeight;
        for (UINT p = 0; p < Count; ++p) {
            out << ',';
            if (sample.mask & (1u << p)) out << sample.ms[p];
        }
        out << '\n';
    }
}
} // namespace gpu
