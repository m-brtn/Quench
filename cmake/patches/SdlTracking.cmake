# `cmake -P` patch for the pinned SDL source (FetchContent PATCH_COMMAND, cmake/Dependencies.cmake); run in the SDL
# source directory. SDL GPU's Direct3D 12 and Vulkan drivers keep a list of the resources each command buffer uses, and
# search it from one end to the other whenever something is bound: a frame with thousands of draws over a scene of
# many meshes, or a traced pass that lists every mesh of the scene, spends milliseconds there. The patch numbers the
# command buffers as they are acquired and stamps a resource with the number of the last one that listed it, so the
# search is one comparison. A resource that two threads bind into two command buffers in turn can be listed twice in
# one of them, which is harmless: each entry holds one reference and releases one. The lists also double when they
# are full instead of growing by one entry. The transfer lists of the Vulkan driver keep SDL's search. Idempotent.
# Drop it when SDL no longer searches (docs/dependencies.md).
set(_marker "Quench patch: tracking")

# Replaces every `old` by `new` in _src; `old` must occur exactly `count` times.
function(_quench_track count old new)
    string(REPLACE "${old}" "" without "${_src}")
    string(LENGTH "${_src}" before)
    string(LENGTH "${without}" after)
    string(LENGTH "${old}" size)
    math(EXPR found "(${before} - ${after}) / ${size}")
    if(NOT found EQUAL count)
        message(FATAL_ERROR "SdlTracking.cmake: expected ${count} matches in ${_file}, found ${found}, of:\n${old}")
    endif()
    string(REPLACE "${old}" "${new}" result "${_src}")
    set(_src "${result}" PARENT_SCOPE)
endfunction()

foreach(_driver d3d12 vulkan)
    set(_file src/gpu/${_driver}/SDL_gpu_${_driver}.c)
    file(READ ${_file} _src)
    string(FIND "${_src}" "${_marker}" _found)
    if(NOT _found EQUAL -1)
        continue()
    endif()
    if(_driver STREQUAL "d3d12")
        set(_name D3D12)
        set(_fields 6)
        set(_kinds Texture Buffer Sampler GraphicsPipeline ComputePipeline)
        set(_header "struct D3D12CommandBuffer\n{\n    // reserved for SDL_gpu\n    CommandBufferCommonHeader common;\n")
        _quench_track(1 "${_header}" "${_header}    Uint64 serial;\n")
        _quench_track(1 "    commandBuffer = D3D12_INTERNAL_AcquireCommandBufferFromPool(renderer);\n"
"    commandBuffer = D3D12_INTERNAL_AcquireCommandBufferFromPool(renderer);
    if (commandBuffer != NULL) {
        commandBuffer->serial = ++renderer->lastSerial;
    }\n")
    else()
        set(_name Vulkan)
        set(_fields 9)
        set(_kinds Texture Buffer Sampler GraphicsPipeline ComputePipeline Framebuffer)
        set(_header "typedef struct VulkanCommandBuffer\n{\n    CommandBufferCommonHeader common;\n")
        _quench_track(1 "${_header}" "${_header}    Uint64 serial;\n")
        _quench_track(1 "    DescriptorSetCache *descriptorSetCache =\n        VULKAN_INTERNAL_AcquireDescriptorSetCache(renderer);\n"
"    commandBuffer->serial = ++renderer->lastSerial;
    DescriptorSetCache *descriptorSetCache =
        VULKAN_INTERNAL_AcquireDescriptorSetCache(renderer);\n")
        # These come from malloc, and a stamp has to start at zero.
        foreach(_kind Texture GraphicsPipeline ComputePipeline Sampler Framebuffer)
            _quench_track(1 "SDL_malloc(sizeof(Vulkan${_kind}))" "SDL_calloc(1, sizeof(Vulkan${_kind}))")
        endforeach()
    endif()
    _quench_track(1 "    SDL_Mutex *acquireCommandBufferLock;\n"
                    "    SDL_Mutex *acquireCommandBufferLock;\n    Uint64 lastSerial; // under that lock\n")
    # Every counted structure gets the stamp; the few that are never listed do not use it.
    _quench_track(${_fields} "    SDL_AtomicInt referenceCount;" "    Uint64 listedBy;\n    SDL_AtomicInt referenceCount;")
    string(FIND "${_src}" "#define TRACK_RESOURCE(" _at)
    string(SUBSTRING "${_src}" 0 ${_at} _head)
    string(SUBSTRING "${_src}" ${_at} -1 _tail)
    set(_src "${_head}// ${_marker}: the serial of the last command buffer that listed a resource stands for the search.
#define LIST_RESOURCE(resource, type, array, count, capacity)                                                 \\
    if (resource->listedBy == commandBuffer->serial) {                                                        \\
        return;                                                                                               \\
    }                                                                                                         \\
    resource->listedBy = commandBuffer->serial;                                                               \\
    if (commandBuffer->count == commandBuffer->capacity) {                                                    \\
        commandBuffer->capacity = commandBuffer->capacity * 2 + 1;                                            \\
        commandBuffer->array = (type *)SDL_realloc(commandBuffer->array, commandBuffer->capacity * sizeof(type)); \\
    }                                                                                                         \\
    commandBuffer->array[commandBuffer->count] = resource;                                                    \\
    commandBuffer->count += 1;                                                                                \\
    SDL_AtomicIncRef(&resource->referenceCount)

${_tail}")
    foreach(_kind ${_kinds})
        string(SUBSTRING ${_kind} 0 1 _first)
        string(TOLOWER ${_first} _first)
        string(SUBSTRING ${_kind} 1 -1 _rest)
        set(_var ${_first}${_rest})
        set(_list "        ${_var},\n        ${_name}${_kind} *,\n        used${_kind}s,\n        used${_kind}Count,\n        used${_kind}Capacity")
        if(_driver STREQUAL "d3d12")
            _quench_track(1 "    TRACK_RESOURCE(\n${_list})\n" "    LIST_RESOURCE(\n${_list});\n")
        else()
            _quench_track(1 "    TRACK_RESOURCE(\n${_list},\n        ${_var}->referenceCount);\n" "    LIST_RESOURCE(\n${_list});\n")
        endif()
    endforeach()
    file(WRITE ${_file} "${_src}")
endforeach()
