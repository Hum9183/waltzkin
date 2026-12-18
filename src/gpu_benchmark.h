#pragma once
#include "gpu.h"
#include <algorithm>
#include <ostream>
#include <cstring>

namespace gpu {
// Measure adjacent A/B draws on the same queue. The caller binds immutable
// constants and renders a complete offscreen image for each draw.
template<class Draw>
bool benchmark(const Device& device, std::ostream& csv, const char* mode, Draw draw, UINT unique, UINT changed, UINT maxError, UINT targets)
{
    constexpr UINT pairs = 12, stamps = pairs * 2 * 3;
    D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, stamps};
    Ptr<ID3D12QueryHeap> heap;
    Resource readback;
    Commands commands;
    UINT64 frequency{};
    if (FAILED(device.queue->GetTimestampFrequency(&frequency)) || !frequency ||
        FAILED(device.device->CreateQueryHeap(&desc, IID_PPV_ARGS(&heap))) ||
        !device.buffer(readback, stamps * sizeof(UINT64), D3D12_HEAP_TYPE_READBACK)) return false;

    // Count invocations in two independent, untimed draws so statistics queries
    // cannot change the timing distribution of the interleaved pairs.
    using Counters = D3D12_QUERY_DATA_PIPELINE_STATISTICS;
    D3D12_QUERY_HEAP_DESC statsDesc{D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, 2};
    Ptr<ID3D12QueryHeap> stats;
    Resource counts;
    Counters invocations[2]{};
    if (FAILED(device.device->CreateQueryHeap(&statsDesc, IID_PPV_ARGS(&stats))) ||
        !device.buffer(counts, sizeof(invocations), D3D12_HEAP_TYPE_READBACK) ||
        !commands.begin(device.device.Get())) return false;
    auto* probe = commands.list.Get();
    constexpr auto type = D3D12_QUERY_TYPE_PIPELINE_STATISTICS;
    for (UINT i = 0; i < 2; ++i) {
        draw(probe, i != 0, [&] { probe->BeginQuery(stats.Get(), type, i); });
        probe->EndQuery(stats.Get(), type, i);
    }
    probe->ResolveQueryData(stats.Get(), type, 0, 2, counts.Get(), 0);
    if (!commands.submit(device.queue.Get()) || !commands.wait()) return false;
    void* mapped{};
    if (FAILED(counts->Map(0, nullptr, &mapped))) return false;
    std::memcpy(invocations, mapped, sizeof(invocations));
    const D3D12_RANGE noWrite{};
    counts->Unmap(0, &noWrite);

    csv << "pair,order,variant,background_ticks,opaque_ticks,hz,mode,probe_vertices,probe_vs,probe_ps,unique_vertices,changed_pixels,max_channel_error,reflection_targets\n";
    for (int batch = -10; batch < 30; ++batch) {
        if (!commands.begin(device.device.Get())) return false;
        auto* list = commands.list.Get();
        UINT index = 0;
        auto mark = [&] { list->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index++); };
        // Balance both variants at each position relative to the batch boundary.
        const UINT phase = static_cast<UINT>(batch + 10) % 2;
        for (UINT k = 0; k < pairs; ++k) {
            for (UINT j = 0; j < 2; ++j) {
                const bool candidate = (k + j + phase) % 2 != 0;
                mark();
                draw(list, candidate, mark);
                mark();
            }
        }
        if (index != stamps) return false;
        list->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, stamps, readback.Get(), 0);
        if (!commands.submit(device.queue.Get()) || !commands.wait()) return false;
        if (batch < 0) continue;

        const D3D12_RANGE range{0, stamps * sizeof(UINT64)};
        void* data{};
        if (FAILED(readback->Map(0, &range, &data))) return false;
        const auto* ticks = static_cast<const UINT64*>(data);
        const bool valid = std::is_sorted(ticks, ticks + stamps);
        if (valid) {
            for (UINT i = 0; i < pairs * 2; ++i) {
                const auto* t = ticks + 3 * i;
                const auto& counters = invocations[(i / 2 + i + phase) % 2];
                csv << batch * pairs + i / 2 << ',' << i % 2 << ',' << ((i / 2 + i + phase) % 2 ? 'B' : 'A')
                    << ',' << t[1] - t[0] << ',' << t[2] - t[1] << ',' << frequency << ',' << mode
                    << ',' << counters.IAVertices << ',' << counters.VSInvocations << ',' << counters.PSInvocations << ',' << unique << ',' << changed << ',' << maxError << ',' << targets << '\n';
            }
        }
        const D3D12_RANGE empty{};
        readback->Unmap(0, &empty);
        if (!valid || !csv) return false;
    }
    return true;
}
} // namespace gpu
