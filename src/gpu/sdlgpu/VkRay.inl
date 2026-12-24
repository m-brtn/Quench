// Compiled after the pinned SDL Vulkan driver, in its translation unit.
#define QVK(name) ((PFN_##name)r->vkGetDeviceProcAddr(r->logicalDevice, #name))

bool quenchVkSupported(SDL_GPUDevice* device) { return ((VulkanRenderer*)device->driverData)->rayQueries; }

static VkDeviceAddress quenchVkAddress(VulkanRenderer* r, VulkanBuffer* b) {
    VkBufferDeviceAddressInfo info = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    info.buffer = b->buffer;
    return QVK(vkGetBufferDeviceAddress)(r->logicalDevice, &info);
}

static VkAccelerationStructureGeometryKHR quenchVkGeometry(bool top, Uint32 vertices) {
    VkAccelerationStructureGeometryKHR g = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    if (top) {
        g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        g.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    } else {
        g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        g.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        g.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        g.geometry.triangles.vertexStride = 12;
        g.geometry.triangles.maxVertex = vertices - 1;
        g.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
    }
    return g;
}

static VkAccelerationStructureBuildGeometryInfoKHR quenchVkInputs(bool top, bool dynamic,
                                                                  const VkAccelerationStructureGeometryKHR* geometry) {
    VkAccelerationStructureBuildGeometryInfoKHR build = {
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build.flags = dynamic ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR
                          : VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    // Rigid meshes are built once and the scene's level is met by every ray. Skinned poses keep the default balance.
    if (top || !dynamic) build.flags |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build.geometryCount = 1;
    build.pGeometries = geometry;
    return build;
}

SDL_GPUBuffer* quenchVkCreate(SDL_GPUDevice* device, bool top, bool dynamic, Uint32 vertices, Uint32 count,
                              Uint32 compact, Uint64* bytes, Uint32* scratch, Uint64* address) {
    VulkanRenderer* r = (VulkanRenderer*)device->driverData;
    VkAccelerationStructureGeometryKHR g = quenchVkGeometry(top, vertices);
    VkAccelerationStructureBuildGeometryInfoKHR in = quenchVkInputs(top, dynamic, &g);
    VkAccelerationStructureBuildSizesInfoKHR sizes = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    if (!compact) {
        QVK(vkGetAccelerationStructureBuildSizesKHR)(r->logicalDevice, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                                     &in, &count, &sizes);
        Uint64 needed = SDL_max(sizes.buildScratchSize, sizes.updateScratchSize) + r->scratchAlignment;
        if (needed > SDL_MAX_UINT32 || !sizes.accelerationStructureSize) return NULL;
        *scratch = (Uint32)needed;
    }
    *bytes = compact ? compact : sizes.accelerationStructureSize;
    // Keep AS addresses stable through SDL's defragmentation.
    VulkanBufferContainer* buffer = VULKAN_INTERNAL_CreateBufferContainer(
        r, *bytes, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ | 0x80000000u, VULKAN_BUFFER_TYPE_GPU, true, NULL);
    if (!buffer) return NULL;
    VulkanBuffer* b = buffer->activeBuffer;
    VkAccelerationStructureCreateInfoKHR create = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    create.type = in.type;
    create.buffer = b->buffer;
    create.size = *bytes;
    if (QVK(vkCreateAccelerationStructureKHR)(r->logicalDevice, &create, NULL, &b->scene) != VK_SUCCESS) {
        VULKAN_ReleaseBuffer(device->driverData, (SDL_GPUBuffer*)buffer);
        return NULL;
    }
    if (!top) {
        VkAccelerationStructureDeviceAddressInfoKHR query = {
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        query.accelerationStructure = b->scene;
        *address = QVK(vkGetAccelerationStructureDeviceAddressKHR)(r->logicalDevice, &query);
    }
    return (SDL_GPUBuffer*)buffer;
}

static void quenchVkBarrier(VulkanCommandBuffer* cmd) {
    VkMemoryBarrier memory = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    cmd->renderer->vkCmdPipelineBarrier(cmd->commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &memory, 0, NULL, 0, NULL);
}

static VulkanBuffer* quenchVkUse(VulkanCommandBuffer* cmd, VulkanBufferContainer* container) {
    VULKAN_INTERNAL_TrackBuffer(cmd, container->activeBuffer);
    return container->activeBuffer;
}

void quenchVkTrack(VulkanCommandBuffer* cmd, VulkanBufferContainer* buffer) { quenchVkUse(cmd, buffer); }

void quenchVkBuild(VulkanCommandBuffer* cmd, VulkanBufferContainer* dest, VulkanBufferContainer* temp, bool dynamic,
                   bool update, Uint32 count, VulkanBufferContainer* vertices, Uint32 offset, Uint32 stride,
                   Uint32 vertexCount, VulkanBufferContainer* indices, Uint32 indexOffset) {
    VulkanRenderer* r = cmd->renderer;
    const bool top = indices == NULL;
    VkAccelerationStructureGeometryKHR g = quenchVkGeometry(top, vertexCount);
    VkDeviceAddress data = quenchVkAddress(r, quenchVkUse(cmd, vertices)) + offset;
    if (top) {
        g.geometry.instances.data.deviceAddress = data;
    } else {
        g.geometry.triangles.vertexData.deviceAddress = data;
        g.geometry.triangles.vertexStride = stride;
        g.geometry.triangles.indexData.deviceAddress = quenchVkAddress(r, quenchVkUse(cmd, indices)) + indexOffset;
    }
    VkAccelerationStructureBuildGeometryInfoKHR in = quenchVkInputs(top, dynamic, &g);
    in.dstAccelerationStructure = quenchVkUse(cmd, dest)->scene;
    if (dynamic && update) {
        in.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
        in.srcAccelerationStructure = in.dstAccelerationStructure;
    }
    const Uint64 mask = r->scratchAlignment - 1;
    in.scratchData.deviceAddress = (quenchVkAddress(r, quenchVkUse(cmd, temp)) + mask) & ~mask;
    VkAccelerationStructureBuildRangeInfoKHR range = {count, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
    quenchVkBarrier(cmd);
    QVK(vkCmdBuildAccelerationStructuresKHR)(cmd->commandBuffer, 1, &in, &ranges);
    quenchVkBarrier(cmd);
}

void quenchVkQuery(VulkanCommandBuffer* cmd, VulkanBufferContainer* buffer) {
    VulkanRenderer* r = cmd->renderer;
    VulkanBuffer* b = quenchVkUse(cmd, buffer);
    if (b->sizes) return;
    VkQueryPoolCreateInfo pool = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    pool.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    pool.queryCount = 1;
    VkEventCreateInfo event = {VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
    if (QVK(vkCreateQueryPool)(r->logicalDevice, &pool, NULL, &b->sizes) != VK_SUCCESS ||
        QVK(vkCreateEvent)(r->logicalDevice, &event, NULL, &b->ready) != VK_SUCCESS)
        return;
    QVK(vkCmdResetQueryPool)(cmd->commandBuffer, b->sizes, 0, 1);
    QVK(vkCmdWriteAccelerationStructuresPropertiesKHR)(cmd->commandBuffer, 1, &b->scene, pool.queryType, b->sizes, 0);
    QVK(vkCmdSetEvent)(cmd->commandBuffer, b->ready, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
}

Uint64 quenchVkSize(SDL_GPUDevice* device, VulkanBufferContainer* buffer) {
    VulkanRenderer* r = (VulkanRenderer*)device->driverData;
    VulkanBuffer* b = buffer->activeBuffer;
    Uint64 size = 0;
    if (!b->ready || QVK(vkGetEventStatus)(r->logicalDevice, b->ready) != VK_EVENT_SET) return 0;
    if (QVK(vkGetQueryPoolResults)(r->logicalDevice, b->sizes, 0, 1, sizeof(size), &size, sizeof(size),
                                   VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return 0;
    return size;
}

void quenchVkCompact(VulkanCommandBuffer* cmd, VulkanBufferContainer* source, VulkanBufferContainer* destination) {
    VulkanRenderer* r = cmd->renderer;
    VkCopyAccelerationStructureInfoKHR copy = {VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR};
    copy.src = quenchVkUse(cmd, source)->scene;
    copy.dst = quenchVkUse(cmd, destination)->scene;
    copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
    quenchVkBarrier(cmd);
    QVK(vkCmdCopyAccelerationStructureKHR)(cmd->commandBuffer, &copy);
    quenchVkBarrier(cmd);
}

void* quenchVkPass(RenderPass* pass, Uint32* count) {
    VulkanCommandBuffer* cmd = (VulkanCommandBuffer*)pass->command_buffer;
    *count = cmd->currentGraphicsPipeline->resourceLayout->fragmentStorageBufferCount;
    return cmd;
}
