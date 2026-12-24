# `cmake -P` patch for the pinned SDL source (FetchContent PATCH_COMMAND, cmake/Dependencies.cmake); run in the SDL
# source directory. SDL GPU's Direct3D 12 driver copies the descriptors of every bind into a shader visible heap of
# 65536 views and one of 2048 samplers (Direct3D's limit), and takes new ones when a heap is full. Two defects:
# it looks for room only for the first descriptor of a table, so that a table of 16 samplers can be written past the
# heap's end, and it goes on with the tables set before the change, which point into the heap that is no longer set.
# A frame with a few hundred materials meets both: about 128 binds of 16 samplers fill a heap. The patch looks for
# room for everything a draw or a dispatch can bind before it writes the first table, and sets every table again
# after a change. It also finds a set of samplers that the command buffer has written before and uses that table
# again: a frame has a few such sets, so its heaps are changed seldom. Idempotent. Drop it when SDL does the same
# (docs/dependencies.md).
set(_marker "Quench patch: descriptor heaps")
set(_file src/gpu/d3d12/SDL_gpu_d3d12.c)
file(READ ${_file} _src)
string(FIND "${_src}" "${_marker}" _found)
if(NOT _found EQUAL -1)
    return()
endif()

# Replaces `old` by `new` in _src; `old` must occur exactly once.
function(_quench_heaps old new)
    string(FIND "${_src}" "${old}" first)
    string(FIND "${_src}" "${old}" last REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "SdlDescriptorHeaps.cmake: expected one match in ${_file} of:\n${old}")
    endif()
    string(REPLACE "${old}" "${new}" result "${_src}")
    set(_src "${result}" PARENT_SCOPE)
endfunction()

_quench_heaps([[    D3D12DescriptorHeap *gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER + 1];
]] [[    D3D12DescriptorHeap *gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER + 1];
    // Quench patch: descriptor heaps. The sampler tables written into the current sampler heap, by their hash.
    struct
    {
        Uint32 count;
        SIZE_T samplers[MAX_TEXTURE_SAMPLERS_PER_STAGE];
        D3D12_GPU_DESCRIPTOR_HANDLE table;
    } samplerTables[64];
]])

# New heaps: nothing is written in them yet.
_quench_heaps([[    commandBuffer->gpuDescriptorHeaps[1] = samplerHeap;
]] [[    commandBuffer->gpuDescriptorHeaps[1] = samplerHeap;
    SDL_zeroa(commandBuffer->samplerTables);
]])

_quench_heaps([[static void D3D12_INTERNAL_WriteGPUDescriptors(
    D3D12CommandBuffer *commandBuffer,
    D3D12_DESCRIPTOR_HEAP_TYPE heapType,
    D3D12_CPU_DESCRIPTOR_HANDLE *resourceDescriptorHandles,
    Uint32 resourceHandleCount,
    D3D12_GPU_DESCRIPTOR_HANDLE *gpuBaseDescriptor)
{
    D3D12DescriptorHeap *heap;
    D3D12_CPU_DESCRIPTOR_HANDLE gpuHeapCpuHandle;

    /* Descriptor overflow, acquire new heaps */
    if (commandBuffer->gpuDescriptorHeaps[heapType]->currentDescriptorIndex >= commandBuffer->gpuDescriptorHeaps[heapType]->maxDescriptors) {
        D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    }

    heap = commandBuffer->gpuDescriptorHeaps[heapType];

    // FIXME: need to error on overflow
]] [[// Room for every table of one draw or dispatch. True: the heaps are new, and every table has to be set again.
static bool D3D12_INTERNAL_ReserveGPUDescriptors(D3D12CommandBuffer *commandBuffer)
{
    const Uint32 views = 2 * (MAX_TEXTURE_SAMPLERS_PER_STAGE + MAX_STORAGE_TEXTURES_PER_STAGE + MAX_STORAGE_BUFFERS_PER_STAGE);
    const Uint32 samplers = 2 * MAX_TEXTURE_SAMPLERS_PER_STAGE;
    D3D12DescriptorHeap *viewHeap = commandBuffer->gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV];
    D3D12DescriptorHeap *samplerHeap = commandBuffer->gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER];

    if (viewHeap != NULL &&
        viewHeap->currentDescriptorIndex + views <= viewHeap->maxDescriptors &&
        samplerHeap->currentDescriptorIndex + samplers <= samplerHeap->maxDescriptors) {
        return false;
    }

    D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    commandBuffer->needVertexSamplerBind = true;
    commandBuffer->needVertexStorageTextureBind = true;
    commandBuffer->needVertexStorageBufferBind = true;
    commandBuffer->needFragmentSamplerBind = true;
    commandBuffer->needFragmentStorageTextureBind = true;
    commandBuffer->needFragmentStorageBufferBind = true;
    commandBuffer->needComputeSamplerBind = true;
    commandBuffer->needComputeReadOnlyStorageTextureBind = true;
    commandBuffer->needComputeReadOnlyStorageBufferBind = true;
    return true;
}

static void D3D12_INTERNAL_WriteGPUDescriptors(
    D3D12CommandBuffer *commandBuffer,
    D3D12_DESCRIPTOR_HEAP_TYPE heapType,
    D3D12_CPU_DESCRIPTOR_HANDLE *resourceDescriptorHandles,
    Uint32 resourceHandleCount,
    D3D12_GPU_DESCRIPTOR_HANDLE *gpuBaseDescriptor)
{
    D3D12DescriptorHeap *heap = commandBuffer->gpuDescriptorHeaps[heapType];
    D3D12_CPU_DESCRIPTOR_HANDLE gpuHeapCpuHandle;

    // The command buffer holds its samplers until it has run, so a handle stands for the same sampler all along.
    if (heapType == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER) {
        Uint64 hash = resourceHandleCount;
        for (Uint32 i = 0; i < resourceHandleCount; i += 1) {
            hash = (hash ^ (Uint64)resourceDescriptorHandles[i].ptr) * 0x9E3779B97F4A7C15ull;
            hash ^= hash >> 32;
        }
        const Uint32 slot = (Uint32)(hash % SDL_arraysize(commandBuffer->samplerTables));
        bool same = commandBuffer->samplerTables[slot].count == resourceHandleCount;
        for (Uint32 i = 0; same && i < resourceHandleCount; i += 1) {
            same = commandBuffer->samplerTables[slot].samplers[i] == resourceDescriptorHandles[i].ptr;
        }
        if (same) {
            *gpuBaseDescriptor = commandBuffer->samplerTables[slot].table;
            return;
        }
        commandBuffer->samplerTables[slot].count = resourceHandleCount;
        for (Uint32 i = 0; i < resourceHandleCount; i += 1) {
            commandBuffer->samplerTables[slot].samplers[i] = resourceDescriptorHandles[i].ptr;
        }
        commandBuffer->samplerTables[slot].table.ptr = heap->descriptorHeapGPUStart.ptr + (heap->currentDescriptorIndex * heap->descriptorSize);
    }

    // D3D12_INTERNAL_ReserveGPUDescriptors has made room.
]])

_quench_heaps([[    D3D12GraphicsPipeline *graphicsPipeline = commandBuffer->currentGraphicsPipeline;

    /* Acquire GPU descriptor heaps if we haven't yet */
    if (commandBuffer->gpuDescriptorHeaps[0] == NULL) {
        D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    }
]] [[    D3D12GraphicsPipeline *graphicsPipeline = commandBuffer->currentGraphicsPipeline;

    D3D12_INTERNAL_ReserveGPUDescriptors(commandBuffer);
]])

# The tables a dispatch writes to are set with its pipeline: in a function of their own, to be set again.
set(_write [[    // Bind write-only resources after setting root signature
    if (pipeline->header.numReadWriteStorageTextures > 0) {]])
string(FIND "${_src}" "${_write}" _from)
string(FIND "${_src}" "static void D3D12_BindComputeSamplers(" _to)
if(_from EQUAL -1 OR _to EQUAL -1 OR _to LESS _from)
    message(FATAL_ERROR "SdlDescriptorHeaps.cmake: the compute write tables are not where they were in ${_file}")
endif()
math(EXPR _length "${_to} - ${_from}")
string(SUBSTRING "${_src}" ${_from} ${_length} _tables)
_quench_heaps("${_tables}" "    D3D12_INTERNAL_BindComputeWriteTables(d3d12CommandBuffer);
}

")
_quench_heaps([[static void D3D12_BindComputePipeline(
    SDL_GPUCommandBuffer *commandBuffer,
    SDL_GPUComputePipeline *computePipeline)
{
    D3D12CommandBuffer *d3d12CommandBuffer = (D3D12CommandBuffer *)commandBuffer;

    /* Acquire GPU descriptor heaps if we haven't yet */
    if (d3d12CommandBuffer->gpuDescriptorHeaps[0] == NULL) {
        D3D12_INTERNAL_SetGPUDescriptorHeaps(d3d12CommandBuffer);
    }

    D3D12ComputePipeline *pipeline = (D3D12ComputePipeline *)computePipeline;
    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandles[MAX_TEXTURE_SAMPLERS_PER_STAGE];
    D3D12_GPU_DESCRIPTOR_HANDLE gpuDescriptorHandle;
]] "static void D3D12_INTERNAL_BindComputeWriteTables(D3D12CommandBuffer *d3d12CommandBuffer)
{
    D3D12ComputePipeline *pipeline = d3d12CommandBuffer->currentComputePipeline;
    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandles[MAX_TEXTURE_SAMPLERS_PER_STAGE];
    D3D12_GPU_DESCRIPTOR_HANDLE gpuDescriptorHandle;

${_tables}static void D3D12_BindComputePipeline(
    SDL_GPUCommandBuffer *commandBuffer,
    SDL_GPUComputePipeline *computePipeline)
{
    D3D12CommandBuffer *d3d12CommandBuffer = (D3D12CommandBuffer *)commandBuffer;

    D3D12_INTERNAL_ReserveGPUDescriptors(d3d12CommandBuffer);

    D3D12ComputePipeline *pipeline = (D3D12ComputePipeline *)computePipeline;
")
_quench_heaps([[    D3D12ComputePipeline *computePipeline = commandBuffer->currentComputePipeline;

    /* Acquire GPU descriptor heaps if we haven't yet */
    if (commandBuffer->gpuDescriptorHeaps[0] == NULL) {
        D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
    }
]] [[    D3D12ComputePipeline *computePipeline = commandBuffer->currentComputePipeline;

    if (D3D12_INTERNAL_ReserveGPUDescriptors(commandBuffer)) {
        D3D12_INTERNAL_BindComputeWriteTables(commandBuffer);
    }
]])
file(WRITE ${_file} "${_src}")
