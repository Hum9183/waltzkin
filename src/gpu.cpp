#include "gpu.h"
#include <cstring>

namespace gpu
{
bool Heap::init(ID3D12Device *d, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count)
{
    D3D12_DESCRIPTOR_HEAP_DESC desc{type, count};
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    step = d->GetDescriptorHandleIncrementSize(type);
    return SUCCEEDED(d->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)));
}
D3D12_CPU_DESCRIPTOR_HANDLE Heap::cpu(UINT i) const
{
    return {heap->GetCPUDescriptorHandleForHeapStart().ptr + step * i};
}
D3D12_GPU_DESCRIPTOR_HANDLE Heap::gpu(UINT i) const
{
    return {heap->GetGPUDescriptorHandleForHeapStart().ptr + step * i};
}

bool Commands::wait() const
{
    if (!value) return true;
    auto done = fence->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    if (done >= value) return true;
    return SUCCEEDED(fence->SetEventOnCompletion(value, nullptr)) && fence->GetCompletedValue() != UINT64_MAX;
}
bool Commands::begin(ID3D12Device *d)
{
    constexpr auto type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (!list)
        return SUCCEEDED(d->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) &&
               SUCCEEDED(d->CreateCommandAllocator(type, IID_PPV_ARGS(&allocator))) &&
               SUCCEEDED(d->CreateCommandList(0, type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
    return wait() && SUCCEEDED(allocator->Reset()) && SUCCEEDED(list->Reset(allocator.Get(), nullptr));
}
bool Commands::submit(ID3D12CommandQueue *q)
{
    if (FAILED(list->Close())) return false;
    ID3D12CommandList *lists[] = {list.Get()};
    q->ExecuteCommandLists(1, lists);
    if (FAILED(q->Signal(fence.Get(), value + 1))) return false;
    ++value;
    return true;
}
void transition(List *list, ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    list->ResourceBarrier(1, &b);
}
bool Device::init()
{
    if (GetEnvironmentVariableW(L"WALTZKIN_D3D12_DEBUG", nullptr, 0)) {
        Ptr<ID3D12Debug> debug;
        if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) return false;
        debug->EnableDebugLayer();
    }
    D3D12_COMMAND_QUEUE_DESC desc{};
    return SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
           SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)));
}
bool Device::buffer(Resource &out, UINT64 size, D3D12_HEAP_TYPE type) const
{
    D3D12_HEAP_PROPERTIES heap{type};
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = size;
    d.Height = d.SampleDesc.Count = 1;
    d.DepthOrArraySize = d.MipLevels = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    // Default buffers promote from COMMON on first copy. Readback heaps require COPY_DEST.
    auto state = D3D12_RESOURCE_STATE_COMMON;
    if (type == D3D12_HEAP_TYPE_UPLOAD) state = D3D12_RESOURCE_STATE_GENERIC_READ;
    if (type == D3D12_HEAP_TYPE_READBACK) state = D3D12_RESOURCE_STATE_COPY_DEST;
    return SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr,
                                                     IID_PPV_ARGS(out.ReleaseAndGetAddressOf())));
}
bool Device::texture(Resource &out, UINT w, UINT h, DXGI_FORMAT format, D3D12_RESOURCE_STATES state,
                     D3D12_RESOURCE_FLAGS flags, UINT layers, UINT mips) const
{
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = static_cast<UINT16>(layers);
    d.MipLevels = static_cast<UINT16>(mips);
    d.SampleDesc.Count = 1;
    d.Format = format;
    d.Flags = flags;
    D3D12_CLEAR_VALUE clear{format};
    if (flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) {
        clear.Format = DXGI_FORMAT_D32_FLOAT;
        clear.DepthStencil.Depth = 1;
    }
    return SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, flags ? &clear : nullptr,
                                                     IID_PPV_ARGS(out.ReleaseAndGetAddressOf())));
}
bool Device::upload(List *list, ID3D12Resource *target, const Pixels *pixels, Resource &staging) const
{
    const auto d = target->GetDesc();
    const UINT count = d.DepthOrArraySize * d.MipLevels;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(count);
    UINT64 bytes;
    device->GetCopyableFootprints(&d, 0, count, 0, layouts.data(), nullptr, nullptr, &bytes);
    if ((!staging || staging->GetDesc().Width < bytes) && !buffer(staging, bytes, D3D12_HEAP_TYPE_UPLOAD)) return false;
    void *mapped;
    const D3D12_RANGE empty{};
    if (FAILED(staging->Map(0, &empty, &mapped))) return false;
    for (UINT i = 0; i < count; ++i) {
        const auto &layout = layouts[i];
        auto *dst = static_cast<BYTE *>(mapped) + layout.Offset;
        const auto *src = static_cast<const BYTE *>(pixels[i].data);
        for (UINT y = 0; y < layout.Footprint.Height; y++)
            memcpy(dst + size_t(y) * layout.Footprint.RowPitch, src + size_t(y) * pixels[i].pitch, pixels[i].pitch);
        D3D12_TEXTURE_COPY_LOCATION from{staging.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        from.PlacedFootprint = layout;
        D3D12_TEXTURE_COPY_LOCATION to{target, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        to.SubresourceIndex = i;
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    }
    staging->Unmap(0, nullptr);
    transition(list, target, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return true;
}
// Asset loading also runs on a worker. Each upload owns its list, staging memory and fence.
bool Device::staticTexture(UINT w, UINT h, UINT layers, DXGI_FORMAT format, const Pixels *data, Resource &out,
                           UINT mips) const
{
    Commands cmd;
    Resource staging;
    return texture(out, w, h, format, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, layers, mips) &&
           cmd.begin(device.Get()) && upload(cmd.list.Get(), out.Get(), data, staging) && cmd.submit(queue.Get()) &&
           cmd.wait();
}
bool Device::vertices(Resource &out, const void *src, UINT size) const
{
    Commands cmd;
    Resource staging;
    if (!buffer(staging, size, D3D12_HEAP_TYPE_UPLOAD) || !buffer(out, size, D3D12_HEAP_TYPE_DEFAULT) ||
        !cmd.begin(device.Get()))
        return false;
    void *data;
    const D3D12_RANGE empty{};
    if (FAILED(staging->Map(0, &empty, &data))) return false;
    memcpy(data, src, size);
    staging->Unmap(0, nullptr);
    cmd.list->CopyBufferRegion(out.Get(), 0, staging.Get(), 0, size);
    transition(cmd.list.Get(), out.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
               D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    return cmd.submit(queue.Get()) && cmd.wait();
}
bool Device::readback(List *list, ID3D12Resource *source, Resource &out, UINT &pitch) const
{
    const auto desc = source->GetDesc();
    UINT64 bytes;
    D3D12_TEXTURE_COPY_LOCATION from{source, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &to.PlacedFootprint, nullptr, nullptr, &bytes);
    pitch = to.PlacedFootprint.Footprint.RowPitch;
    if (!buffer(out, UINT64(pitch) * desc.Height, D3D12_HEAP_TYPE_READBACK)) return false;
    to.pResource = out.Get();
    transition(list, source, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    transition(list, source, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    return true;
}
} // namespace gpu
