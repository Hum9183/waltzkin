#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <vector>

namespace gpu
{
template <typename T> using Ptr = Microsoft::WRL::ComPtr<T>;
using Resource = Ptr<ID3D12Resource>;
using List = ID3D12GraphicsCommandList;
constexpr UINT frameCount = 2;
constexpr DXGI_FORMAT colorFormat = DXGI_FORMAT_B8G8R8A8_UNORM;

struct Heap {
    Ptr<ID3D12DescriptorHeap> heap;
    UINT step{};
    bool init(ID3D12Device *, D3D12_DESCRIPTOR_HEAP_TYPE, UINT);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(UINT i) const;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu(UINT i) const;
};

struct Commands {
    Ptr<ID3D12CommandAllocator> allocator;
    Ptr<List> list;
    Ptr<ID3D12Fence> fence;
    UINT64 value{};
    bool begin(ID3D12Device *);
    bool submit(ID3D12CommandQueue *);
    bool wait() const;
};

void transition(List *, ID3D12Resource *, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);
struct Pixels {
    const void *data;
    UINT pitch;
};
struct Device {
    Ptr<ID3D12Device> device;
    Ptr<ID3D12CommandQueue> queue;
    bool init();
    bool buffer(Resource &, UINT64 size, D3D12_HEAP_TYPE) const;
    bool texture(Resource &, UINT w, UINT h, DXGI_FORMAT, D3D12_RESOURCE_STATES,
                 D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE, UINT layers = 1, UINT mips = 1) const;
    bool upload(List *, ID3D12Resource *, const Pixels *, Resource &staging) const;
    bool staticTexture(UINT w, UINT h, UINT layers, DXGI_FORMAT, const Pixels *, Resource &, UINT mips = 1) const;
    bool uploadBuffer(Resource &, const void *, UINT, D3D12_RESOURCE_STATES) const;
    bool readback(List *, ID3D12Resource *, Resource &, UINT &pitch) const;
};
} // namespace gpu
