# `cmake -P` patch for the pinned SDL source (FetchContent PATCH_COMMAND, cmake/Dependencies.cmake); run in the SDL
# source directory. SDL GPU's Vulkan driver binds the first 4 KiB of every block of uniforms, however much a program
# pushed. A shader that reads on gets zeros on an NVIDIA card (what lies past a binding reads as nothing) and the right
# values through MoltenVK, which does not look at the size: the engine's list of lights is 10.3 KiB
# (LightUniforms, shaders/quench/SceneUniforms.h), and no lamp lit anything on Vulkan. The patch binds 16 KiB, the
# least every Vulkan device can (VkPhysicalDeviceLimits::maxUniformBufferRange). The driver changes to another buffer
# when that much no longer fits behind a block, so its buffers grow with it, from 32 to 128 KiB. Direct3D 12 and Metal bind
# without a size. Idempotent. Drop it when SDL binds what was pushed (docs/dependencies.md).
set(_file src/gpu/vulkan/SDL_gpu_vulkan.c)
set(_marker "Quench patch: uniforms")
file(READ ${_file} _src)
string(FIND "${_src}" "${_marker}" _found)
if(NOT _found EQUAL -1)
    return()
endif()

set(_size "#define MAX_UBO_SECTION_SIZE          4096     // 4   KiB\n")
string(FIND "${_src}" "${_size}" _at)
string(REGEX MATCHALL "UNIFORM_BUFFER_SIZE\\)" _buffers "${_src}")
list(LENGTH _buffers _count)
if(_at EQUAL -1 OR NOT _count EQUAL 2)
    message(FATAL_ERROR "SdlVulkanUniforms.cmake: ${_file} is not the source this patch was written for")
endif()
string(REPLACE "${_size}" "// ${_marker}
#define MAX_UBO_SECTION_SIZE          16384    // 16  KiB
#define VULKAN_UNIFORM_BUFFER_SIZE    131072   // 128 KiB
" _src "${_src}")
string(REPLACE "            UNIFORM_BUFFER_SIZE);" "            VULKAN_UNIFORM_BUFFER_SIZE);" _src "${_src}")
file(WRITE ${_file} "${_src}")
