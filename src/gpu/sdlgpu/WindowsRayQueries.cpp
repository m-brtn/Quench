#include "gpu/sdlgpu/SdlGpu.h"

#include <quench/core/Log.h>

#include <SDL3/SDL_hints.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <d3d12.h>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <wrl/client.h>

extern "C" {
bool quenchVkSupported(SDL_GPUDevice*);
SDL_GPUBuffer* quenchVkCreate(SDL_GPUDevice*, bool, bool, Uint32, Uint32, Uint32, Uint64*, Uint32*, Uint64*);
void quenchVkTrack(void*, void*);
void quenchVkBuild(void*, void*, void*, bool, bool, Uint32, void*, Uint32, Uint32, Uint32, void*, Uint32);
void quenchVkQuery(void*, void*);
Uint64 quenchVkSize(SDL_GPUDevice*, void*);
void quenchVkCompact(void*, void*, void*);
void* quenchVkPass(void*, Uint32*);
ID3D12Device* quenchDxrDevice(SDL_GPUDevice*);
ID3D12CommandQueue* quenchDxrQueue(SDL_GPUDevice*);
ID3D12GraphicsCommandList* quenchDxrCommands(void*);
void quenchDxrInstall(SDL_GPUBuffer*, ID3D12Resource*);
SIZE_T quenchDxrDescriptor(SDL_GPUBuffer*);
ID3D12Resource* quenchDxrUse(void*, void*);
void quenchDxrGeometryState(void*, void*, bool);
void* quenchDxrPass(void*, int, Uint32*);
}

namespace quench::gpu::detail {
using Microsoft::WRL::ComPtr;

struct SdlGpuDevice::DxrBatch {
    ComPtr<ID3D12Fence> fence;
};

// The timestamps of one command buffer: its start, its end and those of its ranges.
struct SdlGpuDevice::DxrTiming {
    static constexpr UINT kStamps = 256;
    struct Range {
        std::string name;
        UINT first = 0, last = 0;
        std::uint32_t depth = 0;
        bool used = false; // a pass ran in it
    };
    ComPtr<ID3D12QueryHeap> heap;
    ComPtr<ID3D12Resource> results;
    ComPtr<ID3D12Fence> done; // reaches value once the GPU has written the results
    UINT64 value = 0;
    std::vector<Range> ranges;
    std::vector<std::size_t> open; // kStamps: a range that found no stamps left
    UINT count = 0;

    UINT stamp(void* cmd) {
        quenchDxrCommands(cmd)->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, count);
        return count++;
    }
};

namespace {
using Inputs = D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS;
using Geometry = D3D12_RAYTRACING_GEOMETRY_DESC;
using Instance = D3D12_RAYTRACING_INSTANCE_DESC;
// VkAccelerationStructureInstanceKHR uses the same 3x4 transform, packed ID/mask and flags, and address.
static_assert(sizeof(Instance) == 64 && D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE == 4 &&
              D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE == 8);

struct Structure {
    SDL_GPUBuffer* buffer = nullptr;
    SDL_GPUTransferBuffer* readback = nullptr;
    std::shared_ptr<SdlGpuDevice::DxrBatch> query;
    UINT64 address = 0, bytes = 0;
    Uint32 scratch = 0;
    bool dynamic = false;
    std::vector<SDL_GPUBuffer*> children;
    std::vector<SDL_GPUBuffer*> uniqueChildren;
    std::uint64_t tracked = 0; // the recording (SdlGpuDevice::recording) whose resource list holds uniqueChildren
};

ComPtr<ID3D12GraphicsCommandList4> list(void* cmd) {
    ComPtr<ID3D12GraphicsCommandList4> result;
    quenchDxrCommands(cmd)->QueryInterface(IID_PPV_ARGS(&result));
    return result;
}

Inputs inputs(bool dynamic, UINT count, Geometry* geometry = nullptr) {
    Inputs in{};
    in.Type = geometry ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL
                       : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    in.Flags = dynamic ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE
                       : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION;
    // Rigid meshes are built once and the scene's level is met by every ray. Skinned poses keep the default balance.
    if (!dynamic || !geometry) in.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    in.NumDescs = count;
    in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    in.pGeometryDescs = geometry;
    return in;
}

Geometry triangles(UINT vertices, UINT count) {
    Geometry g{};
    g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    g.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
    g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    g.Triangles.VertexCount = vertices;
    g.Triangles.IndexCount = count * 3;
    g.Triangles.VertexBuffer.StrideInBytes = 12;
    return g;
}

void barrier(ID3D12GraphicsCommandList* commands) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    commands->ResourceBarrier(1, &b);
}

SDL_GPUBuffer* workspace(SDL_GPUDevice* device, Uint32 size) {
    SDL_GPUBufferCreateInfo info{};
    info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    info.size = size;
    return SDL_CreateGPUBuffer(device, &info);
}

void build(SDL_GPUDevice* device, void* cmd, Structure& target, Inputs in, bool update) {
    SDL_GPUBuffer* scratch = workspace(device, target.scratch);
    if (!scratch) {
        log::error("gpu", "DXR scratch allocation failed: {}", SDL_GetError());
        return;
    }
    auto commands = list(cmd);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
    desc.Inputs = in;
    desc.DestAccelerationStructureData = target.address;
    if (update && target.dynamic) {
        desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
        desc.SourceAccelerationStructureData = target.address;
    }
    quenchDxrUse(cmd, target.buffer);
    desc.ScratchAccelerationStructureData = quenchDxrUse(cmd, scratch)->GetGPUVirtualAddress();
    commands->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
    barrier(commands.Get());
    SDL_ReleaseGPUBuffer(device, scratch);
}
} // namespace

std::uint64_t SdlGpuDevice::recording(void* cmd) {
    std::lock_guard lock(dxrMutex);
    return recordings[cmd];
}

bool SdlGpuDevice::supportsVkRay() const { return quenchVkSupported(m_device); }

bool SdlGpuDevice::supportsDxr() const {
    ID3D12Device* device = quenchDxrDevice(m_device);
    // On by default where the adapter has memory of its own; QUENCH_DXR=0 or 1 decides on any adapter.
    D3D12_FEATURE_DATA_ARCHITECTURE memory{};
    const bool discrete =
        SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &memory, sizeof(memory))) && !memory.UMA;
    if (!SDL_GetHintBoolean("QUENCH_DXR", discrete)) return false;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
    D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_5};
    ComPtr<ID3D12Device5> dxr;
    return SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxr))) &&
           SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) &&
           options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1 &&
           SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) &&
           model.HighestShaderModel >= D3D_SHADER_MODEL_6_5;
}

Result<void*> SdlGpuDevice::createAccelerationStructure(const AccelerationStructureDesc& desc) {
    auto target = std::make_unique<Structure>();
    target->dynamic = desc.allowRefit;
    if (caps.driver == "vulkan") {
        const bool top = desc.level == AccelerationStructureLevel::Top;
        target->buffer = quenchVkCreate(m_device, top, desc.allowRefit, desc.vertexCount,
                                        top ? desc.instanceCapacity : desc.triangleCount, desc.compactedSize,
                                        &target->bytes, &target->scratch, &target->address);
        if (!target->buffer) return Error{"Vulkan acceleration structure allocation failed"};
        return static_cast<void*>(target.release());
    }
    ComPtr<ID3D12Device5> device;
    if (FAILED(quenchDxrDevice(m_device)->QueryInterface(IID_PPV_ARGS(&device)))) return Error{"DXR unavailable"};
    target->bytes = desc.compactedSize;
    if (!desc.compactedSize) {
        Geometry g = triangles(desc.vertexCount, desc.triangleCount);
        const Inputs in = desc.level == AccelerationStructureLevel::Top ? inputs(desc.allowRefit, desc.instanceCapacity)
                                                                        : inputs(desc.allowRefit, 1, &g);
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes{};
        device->GetRaytracingAccelerationStructurePrebuildInfo(&in, &sizes);
        target->bytes = sizes.ResultDataMaxSizeInBytes;
        const auto size = (std::max)(sizes.ScratchDataSizeInBytes, sizes.UpdateScratchDataSizeInBytes);
        if (!target->bytes || size > UINT32_MAX) return Error{"invalid DXR prebuild size"};
        target->scratch = (std::max)(256u, Uint32(size));
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC resource{};
    resource.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    resource.Width = target->bytes;
    resource.Height = resource.SampleDesc.Count = 1;
    resource.DepthOrArraySize = resource.MipLevels = 1;
    resource.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    resource.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> handle;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &resource,
                                               D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, nullptr,
                                               IID_PPV_ARGS(&handle))))
        return Error{"DXR acceleration structure allocation failed"};
    SDL_GPUBufferCreateInfo info{};
    info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
    info.size = 4;
    target->buffer = SDL_CreateGPUBuffer(m_device, &info);
    if (!target->buffer) return Error{SDL_GetError()};
    target->address = handle->GetGPUVirtualAddress();
    quenchDxrInstall(target->buffer, handle.Detach());
    if (desc.level == AccelerationStructureLevel::Top) {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.RaytracingAccelerationStructure.Location = target->address;
        device->CreateShaderResourceView(nullptr, &view, {quenchDxrDescriptor(target->buffer)});
    }
    return static_cast<void*>(target.release());
}

void SdlGpuDevice::releaseStructure(void* native) noexcept {
    std::unique_ptr<Structure> s(static_cast<Structure*>(native));
    if (s->readback) SDL_ReleaseGPUTransferBuffer(m_device, s->readback);
    SDL_ReleaseGPUBuffer(m_device, s->buffer);
}

std::uint64_t SdlGpuDevice::accelerationStructureBytes(void* native) const {
    return static_cast<Structure*>(native)->bytes;
}

void SdlGpuDevice::buildBottomLevel(void* cmd, void* native, const RayGeometry& mesh, bool refit) {
    auto& s = *static_cast<Structure*>(native);
    if (caps.driver == "vulkan") {
        auto* temp = workspace(m_device, s.scratch);
        if (!temp) return log::error("gpu", "Vulkan scratch allocation failed");
        quenchVkBuild(cmd, s.buffer, temp, s.dynamic, refit, mesh.triangleCount, mesh.vertices.native,
                      mesh.vertexOffset, mesh.vertexStride, mesh.vertexCount, mesh.indices.native, mesh.indexOffset);
        SDL_ReleaseGPUBuffer(m_device, temp);
        return;
    }
    Geometry g = triangles(mesh.vertexCount, mesh.triangleCount);
    g.Triangles.VertexBuffer.StartAddress =
        quenchDxrUse(cmd, mesh.vertices.native)->GetGPUVirtualAddress() + mesh.vertexOffset;
    g.Triangles.VertexBuffer.StrideInBytes = mesh.vertexStride;
    g.Triangles.IndexBuffer = quenchDxrUse(cmd, mesh.indices.native)->GetGPUVirtualAddress() + mesh.indexOffset;
    quenchDxrGeometryState(cmd, mesh.vertices.native, false);
    if (mesh.indices.native != mesh.vertices.native) quenchDxrGeometryState(cmd, mesh.indices.native, false);
    build(m_device, cmd, s, inputs(s.dynamic, 1, &g), refit);
    quenchDxrGeometryState(cmd, mesh.vertices.native, true);
    if (mesh.indices.native != mesh.vertices.native) quenchDxrGeometryState(cmd, mesh.indices.native, true);
}

void SdlGpuDevice::buildTopLevel(void* cmd, void* native, std::span<const RayInstance> instances, bool refit) {
    auto& s = *static_cast<Structure*>(native);
    Inputs in = inputs(s.dynamic, UINT(instances.size()));
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = Uint32((std::max)(size_t(1), instances.size()) * sizeof(Instance));
    auto* upload = SDL_CreateGPUTransferBuffer(m_device, &info);
    auto* out = upload ? static_cast<Instance*>(SDL_MapGPUTransferBuffer(m_device, upload, false)) : nullptr;
    if (!out) {
        if (upload) SDL_ReleaseGPUTransferBuffer(m_device, upload);
        log::error("gpu", "Ray instance upload failed: {}", SDL_GetError());
        return;
    }
    refit = refit && s.children.size() == instances.size();
    s.children.resize(instances.size());
    for (size_t i = 0; i < instances.size(); ++i) {
        const auto& instance = instances[i];
        auto& child = *static_cast<Structure*>(Access::native(*instance.bottomLevel));
        refit = refit && s.children[i] == child.buffer;
        s.children[i] = child.buffer;
        Instance item{};
        std::memcpy(item.Transform, instance.transform.data(), sizeof(item.Transform));
        item.InstanceID = instance.id;
        item.InstanceMask = instance.mask;
        // DXR's default winding matches Quench in object space, including mirrored instances.
        if (any(instance.flags & RayInstanceFlags::NonOpaque))
            item.Flags |= D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE;
        if (any(instance.flags & RayInstanceFlags::Opaque)) item.Flags |= D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE;
        item.AccelerationStructure = child.address;
        out[i] = item;
    }
    SDL_UnmapGPUTransferBuffer(m_device, upload);
    // SDL searches the command buffer's resource list on every track. A whole forest can share one mesh.
    if (!refit) {
        s.uniqueChildren = s.children;
        std::ranges::sort(s.uniqueChildren);
        const auto duplicates = std::ranges::unique(s.uniqueChildren);
        s.uniqueChildren.erase(duplicates.begin(), duplicates.end());
    }
    if (caps.driver == "vulkan") {
        for (auto* child : s.uniqueChildren) quenchVkTrack(cmd, child);
        s.tracked = recording(cmd);
        auto* temp = workspace(m_device, s.scratch);
        if (temp) {
            quenchVkBuild(cmd, s.buffer, temp, s.dynamic, refit, in.NumDescs, upload, 0, 0, 0, nullptr, 0);
            SDL_ReleaseGPUBuffer(m_device, temp);
        } else {
            log::error("gpu", "Vulkan scratch allocation failed");
        }
        SDL_ReleaseGPUTransferBuffer(m_device, upload);
        return;
    }
    for (auto* child : s.uniqueChildren) quenchDxrUse(cmd, child);
    s.tracked = recording(cmd);
    in.InstanceDescs = quenchDxrUse(cmd, upload)->GetGPUVirtualAddress();
    build(m_device, cmd, s, in, refit);
    SDL_ReleaseGPUTransferBuffer(m_device, upload);
}

void SdlGpuDevice::bindAccelerationStructure(void* pass, ShaderStage stage, std::uint32_t slot, void* native) {
    auto& s = *static_cast<Structure*>(native);
    Uint32 count = 0;
    // Once per command buffer: SDL searches its whole list for every resource, and a frame has many traced passes.
    const auto track = [&](void* commands, auto use) {
        const std::uint64_t now = recording(commands);
        if (now != 0 && s.tracked == now) return;
        for (auto* child : s.uniqueChildren) use(commands, child);
        s.tracked = now;
    };
    if (caps.driver == "vulkan") {
        if (stage != ShaderStage::Fragment || slot != 0) return;
        void* commands = quenchVkPass(pass, &count);
        track(commands, quenchVkTrack);
        if (count) SDL_BindGPUFragmentStorageBuffers(static_cast<SDL_GPURenderPass*>(pass), count - 1, &s.buffer, 1);
        return;
    }
    void* cmd = quenchDxrPass(pass, int(stage), &count);
    track(cmd, quenchDxrUse);
    // Quench places the single scene after the stage's read-only buffers.
    if (!count || slot != 0) return;
    if (stage == ShaderStage::Fragment)
        SDL_BindGPUFragmentStorageBuffers(static_cast<SDL_GPURenderPass*>(pass), count - 1, &s.buffer, 1);
    else if (stage == ShaderStage::Vertex)
        SDL_BindGPUVertexStorageBuffers(static_cast<SDL_GPURenderPass*>(pass), count - 1, &s.buffer, 1);
    else
        SDL_BindGPUComputeStorageBuffers(static_cast<SDL_GPUComputePass*>(pass), count - 1, &s.buffer, 1);
}

std::shared_ptr<SdlGpuDevice::DxrBatch> SdlGpuDevice::takeBatch(void* cmd) {
    if (!caps.rayTracing || caps.driver != "direct3d12") return {};
    std::lock_guard lock(dxrMutex);
    auto entry = dxrBatches.extract(cmd);
    return entry.empty() ? nullptr : std::move(entry.mapped());
}

void SdlGpuDevice::finishBatch(const std::shared_ptr<DxrBatch>& batch) {
    if (batch && FAILED(quenchDxrQueue(m_device)->Signal(batch->fence.Get(), 1)))
        log::error("gpu", "DXR compaction fence signal failed");
}

void SdlGpuDevice::queryCompactedSize(void* cmd, void* native) {
    auto& s = *static_cast<Structure*>(native);
    if (s.dynamic || s.query) return;
    if (caps.driver == "vulkan") return quenchVkQuery(cmd, s.buffer);
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = sizeof(UINT64);
    if (!s.readback) s.readback = SDL_CreateGPUTransferBuffer(m_device, &info);
    if (!s.readback) return;
    {
        std::lock_guard lock(dxrMutex);
        auto& batch = dxrBatches[cmd];
        if (!batch) {
            auto next = std::make_shared<DxrBatch>();
            if (FAILED(quenchDxrDevice(m_device)->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&next->fence))))
                return;
            batch = std::move(next);
        }
        s.query = batch;
    }
    SDL_GPUBuffer* tmp = workspace(m_device, sizeof(UINT64));
    if (!tmp) {
        s.query.reset();
        return;
    }
    auto commands = list(cmd);
    auto* staging = quenchDxrUse(cmd, tmp);
    quenchDxrUse(cmd, s.buffer);
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC post{};
    post.DestBuffer = staging->GetGPUVirtualAddress();
    post.InfoType = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE;
    commands->EmitRaytracingAccelerationStructurePostbuildInfo(&post, 1, &s.address);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = staging;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    commands->ResourceBarrier(1, &b);
    commands->CopyBufferRegion(quenchDxrUse(cmd, s.readback), 0, staging, 0, sizeof(UINT64));
    SDL_ReleaseGPUBuffer(m_device, tmp);
}

std::optional<std::uint32_t> SdlGpuDevice::compactedSize(void* native) const {
    auto& s = *static_cast<Structure*>(native);
    if (caps.driver == "vulkan") {
        const auto size = quenchVkSize(m_device, s.buffer);
        if (!size) return std::nullopt;
        return size < s.bytes && size <= UINT32_MAX ? Uint32(size) : 0u;
    }
    if (!s.query || s.query->fence->GetCompletedValue() != 1) return std::nullopt;
    auto* data = SDL_MapGPUTransferBuffer(m_device, s.readback, false);
    if (!data) return std::nullopt;
    UINT64 size;
    std::memcpy(&size, data, sizeof(size));
    SDL_UnmapGPUTransferBuffer(m_device, s.readback);
    return size < s.bytes && size <= UINT32_MAX ? Uint32(size) : 0u;
}

void SdlGpuDevice::copyAndCompact(void* cmd, void* source, void* destination) {
    auto& src = *static_cast<Structure*>(source);
    auto& dst = *static_cast<Structure*>(destination);
    if (caps.driver == "vulkan") return quenchVkCompact(cmd, src.buffer, dst.buffer);
    quenchDxrUse(cmd, src.buffer);
    quenchDxrUse(cmd, dst.buffer);
    auto commands = list(cmd);
    commands->CopyRaytracingAccelerationStructure(dst.address, src.address,
                                                  D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
    barrier(commands.Get());
}

// ------------------------------------------------------------------ timestamps (Direct3D 12)

bool SdlGpuDevice::initTiming() {
    UINT64 frequency = 0;
    if (FAILED(quenchDxrQueue(m_device)->GetTimestampFrequency(&frequency))) return false;
    timerFrequency = frequency;
    return frequency != 0;
}

void SdlGpuDevice::startTiming(void* cmd) {
    std::shared_ptr<DxrTiming> timing;
    {
        std::lock_guard lock(dxrMutex);
        const auto idle =
            std::ranges::find_if(freeTimings, [](const auto& t) { return t->done->GetCompletedValue() >= t->value; });
        if (idle != freeTimings.end()) {
            timing = std::move(*idle);
            freeTimings.erase(idle);
        }
    }
    if (!timing) {
        timing = std::make_shared<DxrTiming>();
        ID3D12Device* device = quenchDxrDevice(m_device);
        D3D12_QUERY_HEAP_DESC heap{};
        heap.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        heap.Count = DxrTiming::kStamps;
        D3D12_HEAP_PROPERTIES readback{};
        readback.Type = D3D12_HEAP_TYPE_READBACK;
        readback.CreationNodeMask = readback.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = DxrTiming::kStamps * sizeof(UINT64);
        buffer.Height = buffer.SampleDesc.Count = 1;
        buffer.DepthOrArraySize = buffer.MipLevels = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateQueryHeap(&heap, IID_PPV_ARGS(&timing->heap))) ||
            FAILED(device->CreateCommittedResource(&readback, D3D12_HEAP_FLAG_NONE, &buffer,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(&timing->results))) ||
            FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&timing->done))))
            return; // this command buffer goes untimed
    }
    timing->ranges.clear();
    timing->open.clear();
    timing->count = 0;
    timing->stamp(cmd);
    std::lock_guard lock(dxrMutex);
    openTimings[cmd] = std::move(timing);
}

void SdlGpuDevice::beginTiming(void* cmd, const char* name) {
    std::lock_guard lock(dxrMutex);
    const auto it = openTimings.find(cmd);
    if (it == openTimings.end()) return;
    DxrTiming& t = *it->second;
    // Room for the ends of this range and the open ones, and for the command buffer's own.
    if (t.count + t.open.size() + 3 > DxrTiming::kStamps) return t.open.push_back(DxrTiming::kStamps);
    t.ranges.push_back({.name = name, .depth = std::uint32_t(t.open.size())});
    t.open.push_back(t.ranges.size() - 1);
    t.ranges.back().first = t.stamp(cmd);
}

void SdlGpuDevice::endTiming(void* cmd) {
    std::lock_guard lock(dxrMutex);
    const auto it = openTimings.find(cmd);
    if (it == openTimings.end() || it->second->open.empty()) return;
    DxrTiming& t = *it->second;
    const std::size_t range = t.open.back();
    t.open.pop_back();
    if (range != DxrTiming::kStamps) t.ranges[range].last = t.stamp(cmd);
}

void SdlGpuDevice::noteWork(void* cmd) {
    if (!caps.gpuPassTiming) return;
    std::lock_guard lock(dxrMutex);
    const auto it = openTimings.find(cmd);
    if (it == openTimings.end()) return;
    for (const std::size_t range : it->second->open)
        if (range != DxrTiming::kStamps) it->second->ranges[range].used = true;
}

std::shared_ptr<SdlGpuDevice::DxrTiming> SdlGpuDevice::resolveTiming(void* cmd) {
    std::shared_ptr<DxrTiming> timing;
    {
        std::lock_guard lock(dxrMutex);
        auto entry = openTimings.extract(cmd);
        if (entry.empty()) return {};
        timing = std::move(entry.mapped());
    }
    const UINT end = timing->stamp(cmd);
    for (const std::size_t range : timing->open)
        if (range != DxrTiming::kStamps) timing->ranges[range].last = end;
    quenchDxrCommands(cmd)->ResolveQueryData(timing->heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, timing->count,
                                             timing->results.Get(), 0);
    return timing;
}

void SdlGpuDevice::submittedTiming(const std::shared_ptr<DxrTiming>& timing, void* fence) {
    if (!timing) return;
    if (FAILED(quenchDxrQueue(m_device)->Signal(timing->done.Get(), ++timing->value))) return;
    std::lock_guard lock(dxrMutex);
    if (fence)
        fenceTimings[fence] = timing;
    else
        freeTimings.push_back(timing);
}

void SdlGpuDevice::dropTiming(void* cmd) {
    std::lock_guard lock(dxrMutex);
    auto entry = openTimings.extract(cmd);
    if (!entry.empty()) freeTimings.push_back(std::move(entry.mapped()));
}

void SdlGpuDevice::releaseTiming(void* fence) {
    std::lock_guard lock(dxrMutex);
    auto entry = fenceTimings.extract(fence);
    if (!entry.empty()) freeTimings.push_back(std::move(entry.mapped()));
}

void SdlGpuDevice::clearTimings() {
    std::lock_guard lock(dxrMutex);
    openTimings.clear();
    fenceTimings.clear();
    freeTimings.clear();
}

namespace {
// The timestamps of a command buffer whose SDL fence has signalled, in milliseconds from the first one. The fence of
// the results follows it on the queue at once, so the wait is one for microseconds.
std::vector<double> stampsOf(const SdlGpuDevice::DxrTiming& t, std::uint64_t frequency) {
    if (t.done->GetCompletedValue() < t.value && FAILED(t.done->SetEventOnCompletion(t.value, nullptr))) return {};
    const D3D12_RANGE written{0, t.count * sizeof(UINT64)};
    void* data = nullptr;
    if (FAILED(t.results->Map(0, &written, &data))) return {};
    std::vector<UINT64> ticks(t.count);
    std::memcpy(ticks.data(), data, written.End);
    const D3D12_RANGE none{};
    t.results->Unmap(0, &none);
    std::vector<double> ms;
    for (const UINT64 tick : ticks)
        ms.push_back(tick > ticks.front() ? 1000.0 * double(tick - ticks.front()) / double(frequency) : 0.0);
    return ms;
}
} // namespace

std::optional<double> SdlGpuDevice::gpuMilliseconds(void* fence) const {
    std::lock_guard lock(dxrMutex);
    const auto it = fenceTimings.find(fence);
    if (it == fenceTimings.end()) return std::nullopt;
    const std::vector<double> ms = stampsOf(*it->second, timerFrequency);
    if (ms.empty()) return std::nullopt;
    // Both stamps of a small command buffer can be the same (seen on an NVIDIA L4): it ran, so at least one tick.
    return std::max(ms.back(), 1000.0 / double(timerFrequency));
}

std::vector<GpuTiming> SdlGpuDevice::gpuTimings(void* fence) const {
    std::lock_guard lock(dxrMutex);
    const auto it = fenceTimings.find(fence);
    if (it == fenceTimings.end()) return {};
    const std::vector<double> ms = stampsOf(*it->second, timerFrequency);
    std::vector<GpuTiming> out;
    if (ms.empty()) return out;
    for (const DxrTiming::Range& r : it->second->ranges) {
        if (!r.used) continue;
        out.push_back({.name = r.name,
                       .milliseconds = ms[r.last] - ms[r.first],
                       .startMilliseconds = ms[r.first],
                       .endMilliseconds = ms[r.last],
                       .depth = r.depth});
    }
    return out;
}
} // namespace quench::gpu::detail
