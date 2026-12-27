# `cmake -P` patch for the pinned SDL source (FetchContent PATCH_COMMAND, cmake/Dependencies.cmake); run in the SDL
# source directory. When SDL GPU's Vulkan driver defragments its memory it copies a 3D texture level by level, each
# with the depth of level 0: VUID-vkCmdCopyImage-srcOffset-00147 for a volume with mips, as the clouds' noise is
# (src/render/Clouds.cpp). The patch halves the depth with the level, like the width and the height. Idempotent.
set(_file src/gpu/vulkan/SDL_gpu_vulkan.c)
file(READ ${_file} _src)
set(_marker "Quench patch: volume levels")
string(FIND "${_src}" "${_marker}" _found)
if(NOT _found EQUAL -1)
    return()
endif()
set(_old "                imageCopy.extent.depth = info.type == SDL_GPU_TEXTURETYPE_3D ? info.layer_count_or_depth : 1;\n")
string(FIND "${_src}" "${_old}" _at)
string(FIND "${_src}" "${_old}" _last REVERSE)
if(_at EQUAL -1 OR NOT _at EQUAL _last)
    message(FATAL_ERROR "SdlVulkanVolumes.cmake: expected one copy of a texture's levels in ${_file}")
endif()
set(_new "                imageCopy.extent.depth = info.type == SDL_GPU_TEXTURETYPE_3D // ${_marker}
                                             ? SDL_max(1, info.layer_count_or_depth >> srcSubresource->level)
                                             : 1;\n")
string(REPLACE "${_old}" "${_new}" _src "${_src}")
file(WRITE ${_file} "${_src}")
