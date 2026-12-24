// Optional on the selected physical device. Keep SDL's feature chain intact on fallback. On by default on a discrete
// GPU; QUENCH_VKRT=0 or 1 decides on any device.
VkPhysicalDeviceAccelerationStructureFeaturesKHR structures = {
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
VkPhysicalDeviceRayQueryFeaturesKHR queries = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
VkPhysicalDeviceBufferDeviceAddressFeatures addresses = {
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
renderer->rayQueries = false;
if (SDL_GetHintBoolean("QUENCH_VKRT", renderer->physicalDeviceProperties.properties.deviceType ==
                                          VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) &&
    !features->usesCustomVulkanOptions &&
    renderer->physicalDeviceProperties.properties.apiVersion >= VK_API_VERSION_1_2) {
    const char* names[] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME,
                           VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
    Uint32 n = 0, found = 0;
    renderer->vkEnumerateDeviceExtensionProperties(renderer->physicalDevice, NULL, &n, NULL);
    VkExtensionProperties* props = SDL_calloc(n, sizeof(*props));
    if (props &&
        renderer->vkEnumerateDeviceExtensionProperties(renderer->physicalDevice, NULL, &n, props) == VK_SUCCESS) {
        for (Uint32 j = 0; j < n; ++j)
            for (Uint32 k = 0; k < SDL_arraysize(names); ++k)
                if (SDL_strcmp(props[j].extensionName, names[k]) == 0) found |= 1u << k;
    }
    SDL_free(props);
    if (found == 7 && renderer->vkGetPhysicalDeviceFeatures2) {
        VkPhysicalDeviceFeatures2 support = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        support.pNext = &addresses;
        addresses.pNext = &structures;
        structures.pNext = &queries;
        renderer->vkGetPhysicalDeviceFeatures2(renderer->physicalDevice, &support);
        if (addresses.bufferDeviceAddress && structures.accelerationStructure && queries.rayQuery) {
            VkPhysicalDeviceAccelerationStructurePropertiesKHR limits = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
            VkPhysicalDeviceProperties2 details = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            details.pNext = &limits;
            renderer->vkGetPhysicalDeviceProperties2KHR(renderer->physicalDevice, &details);
            renderer->scratchAlignment = limits.minAccelerationStructureScratchOffsetAlignment;
            addresses.bufferDeviceAddressCaptureReplay = addresses.bufferDeviceAddressMultiDevice = VK_FALSE;
            structures.accelerationStructureCaptureReplay = structures.accelerationStructureIndirectBuild = VK_FALSE;
            structures.accelerationStructureHostCommands =
                structures.descriptorBindingAccelerationStructureUpdateAfterBind = VK_FALSE;
            queries.pNext = (void*)deviceCreateInfo.pNext;
            deviceCreateInfo.pNext = &addresses;
            for (Uint32 k = 0; k < SDL_arraysize(names); ++k) deviceExtensions[extensionCount++] = names[k];
            deviceCreateInfo.enabledExtensionCount = extensionCount;
            renderer->rayQueries = true;
        }
    }
}
