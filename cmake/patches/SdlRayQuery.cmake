# Extend the pinned SDL Vulkan driver in the build tree. Fail on a changed integration point.
set(vk_dir "${sdl3_SOURCE_DIR}/src/gpu/vulkan")
set(vk_driver "${vk_dir}/SDL_gpu_vulkan.c")
set(vk_hooks "${Quench_SOURCE_DIR}/src/gpu/sdlgpu")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${vk_driver}" "${vk_hooks}/VkFeatures.inl" "${vk_hooks}/VkRay.inl")
file(READ "${vk_driver}" code)
function(vk_replace old new)
    string(FIND "${code}" "${old}" pos)
    if(pos LESS 0)
        message(FATAL_ERROR "SDL Vulkan driver changed at ${old}")
    endif()
    string(REPLACE "${old}" "${new}" code "${code}")
    set(code "${code}" PARENT_SCOPE)
endfunction()

vk_replace("VkDevice logicalDevice;" "VkDevice logicalDevice;
    bool rayQueries;
    Uint32 scratchAlignment;")
vk_replace("VkBuffer buffer;
    VulkanMemoryUsedRegion" "VkBuffer buffer;
    VkAccelerationStructureKHR scene;
    VkQueryPool sizes;
    VkEvent ready;
    VulkanMemoryUsedRegion")
vk_replace("    renderer->vkDestroyBuffer(" [=[
    if (buffer->scene) {
        VkDevice d = renderer->logicalDevice;
        ((PFN_vkDestroyAccelerationStructureKHR)renderer->vkGetDeviceProcAddr(d, "vkDestroyAccelerationStructureKHR"))(d, buffer->scene, NULL);
        if (buffer->sizes) ((PFN_vkDestroyQueryPool)renderer->vkGetDeviceProcAddr(d, "vkDestroyQueryPool"))(d, buffer->sizes, NULL);
        if (buffer->ready) ((PFN_vkDestroyEvent)renderer->vkGetDeviceProcAddr(d, "vkDestroyEvent"))(d, buffer->ready, NULL);
    }
    renderer->vkDestroyBuffer(]=])
vk_replace("extensionCount + features->additionalDeviceExtensionCount);" "extensionCount + features->additionalDeviceExtensionCount + 3);")
vk_replace("appInfo.apiVersion = features->usesCustomVulkanOptions" [=[appInfo.apiVersion = SDL_GetHintBoolean("QUENCH_VKRT", true) && vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion") ? VK_API_VERSION_1_2 : features->usesCustomVulkanOptions]=])
file(READ "${vk_hooks}/VkFeatures.inl" features)
vk_replace("    vulkanResult = renderer->vkCreateDevice(" "${features}
    vulkanResult = renderer->vkCreateDevice(")

vk_replace("    result = renderer->vkAllocateMemory(" [=[
    VkMemoryAllocateFlagsInfo addresses = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO };
    addresses.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    if (renderer->rayQueries) allocInfo.pNext = &addresses;
    result = renderer->vkAllocateMemory(]=])
vk_replace("    createinfo.usage = vulkanUsageFlags;" [=[
    if (renderer->rayQueries && type != VULKAN_BUFFER_TYPE_UNIFORM) {
        vulkanUsageFlags |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        if (usageFlags & 0x80000000u) vulkanUsageFlags |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;
    }
    createinfo.usage = vulkanUsageFlags;]=])

# The high bit distinguishes the final scene binding in both layout caches. Public counts stay unchanged.
vk_replace("vulkanShader->numStorageBuffers = createinfo->num_storage_buffers;" [=[vulkanShader->numStorageBuffers = createinfo->num_storage_buffers;
    if (createinfo->props && SDL_GetBooleanProperty(createinfo->props, "quench.scene", false))
        vulkanShader->numStorageBuffers |= 0x80000000u;]=])
vk_replace("pipelineResourceLayout->fragmentStorageBufferCount = fragmentShader->numStorageBuffers;"
           "pipelineResourceLayout->fragmentStorageBufferCount = fragmentShader->numStorageBuffers & 0x7fffffffu;")
vk_replace("key.storageBufferCount = storageBufferCount;" "key.storageBufferCount = storageBufferCount;
    const bool scene = (storageBufferCount & 0x80000000u) != 0;
    storageBufferCount &= 0x7fffffffu;")
vk_replace("DescriptorSetLayoutID ID;" "DescriptorSetLayoutID ID;
    bool hasScene;")
vk_replace("layout->storageBufferCount = storageBufferCount;" "layout->storageBufferCount = storageBufferCount;
    layout->hasScene = scene;")
vk_replace("    // Category 2
    for (Uint32 i = 0; i < writeStorageTextureCount;" "    if (scene) descriptorSetLayoutBindings[samplerCount + storageTextureCount + storageBufferCount - 1].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    // Category 2
    for (Uint32 i = 0; i < writeStorageTextureCount;")

vk_replace("    descriptorPoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;" "    if (descriptorSetLayout->hasScene)
        descriptorPoolSizes[descriptorSetLayout->samplerCount + descriptorSetLayout->storageTextureCount + descriptorSetLayout->storageBufferCount - 1].type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    descriptorPoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;")
vk_replace("    VkBuffer fragmentStorageBufferBindings[" "    VkAccelerationStructureKHR boundScene;
    VkBuffer fragmentStorageBufferBindings[")
vk_replace("            vulkanCommandBuffer->fragmentStorageBufferBindings[firstSlot + i] =" "            if (bufferContainer->activeBuffer->scene) vulkanCommandBuffer->boundScene = bufferContainer->activeBuffer->scene;
            vulkanCommandBuffer->fragmentStorageBufferBindings[firstSlot + i] =")
vk_replace("    VkDescriptorBufferInfo bufferInfos[MAX_STORAGE_BUFFERS_PER_STAGE * 2];" "    VkWriteDescriptorSetAccelerationStructureKHR sceneWrite = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
    VkDescriptorBufferInfo bufferInfos[MAX_STORAGE_BUFFERS_PER_STAGE * 2];")
vk_replace("            bufferInfos[bufferInfoCount].buffer = commandBuffer->fragmentStorageBufferBindings[i];" [=[
            if (resourceLayout->descriptorSetLayouts[2]->hasScene && i + 1 == resourceLayout->fragmentStorageBufferCount) {
                sceneWrite.accelerationStructureCount = 1;
                sceneWrite.pAccelerationStructures = &commandBuffer->boundScene;
                currentWriteDescriptorSet->pNext = &sceneWrite;
                currentWriteDescriptorSet->descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
                currentWriteDescriptorSet->pBufferInfo = NULL;
                ++writeCount;
                continue;
            }
            bufferInfos[bufferInfoCount].buffer = commandBuffer->fragmentStorageBufferBindings[i];]=])

file(READ "${vk_hooks}/VkRay.inl" ray)
set(output "${CMAKE_CURRENT_BINARY_DIR}/VkBridge.c")
file(CONFIGURE OUTPUT "${output}" CONTENT "// Quench-modified SDL Vulkan driver with optional ray queries.\n${code}\n${ray}\n" @ONLY)
set_source_files_properties("${vk_driver}" TARGET_DIRECTORY SDL3-static PROPERTIES HEADER_FILE_ONLY TRUE)
set_source_files_properties("${output}" TARGET_DIRECTORY SDL3-static PROPERTIES INCLUDE_DIRECTORIES "${vk_dir}")
target_sources(SDL3-static PRIVATE "${output}")
