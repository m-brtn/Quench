cmake_minimum_required(VERSION 3.28)
# macOS deployment target when the engine is built on its own (a game sets its own before project()). 14.0 matches the
# metallib target. iOS presets set their own target (26.0).
if(NOT DEFINED PROJECT_NAME AND CMAKE_HOST_APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS"
   AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "Minimum macOS version" FORCE)
endif()
project(Quench VERSION 0.47.2 LANGUAGES C CXX)
# A sandbox can block CMake's sysctl probe. Keep native compiler flags stable
# across reconfiguration while respecting toolchains and universal builds.
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT CMAKE_CROSSCOMPILING AND NOT CMAKE_OSX_ARCHITECTURES
   AND CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(arm64|x86_64)$")
    set(CMAKE_OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")
endif()
if(APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++20 modules in the engine or its dependencies: skip the dependency scan.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

option(QUENCH_BUILD_TESTS "Build the engine tests" ${PROJECT_IS_TOP_LEVEL})
option(QUENCH_BUILD_EXAMPLES "Build the examples (examples/)" ${PROJECT_IS_TOP_LEVEL})
# Inside a game the engine is built without -Werror: a warning added by a newer compiler must not break the game.
option(QUENCH_WERROR "Treat warnings in engine targets as errors" ${PROJECT_IS_TOP_LEVEL})
set(QUENCH_ASSERTS AUTO CACHE STRING "QUENCH_ASSERT: AUTO (on unless NDEBUG), ON or OFF")
set_property(CACHE QUENCH_ASSERTS PROPERTY STRINGS AUTO ON OFF)
set(QUENCH_ASSET_OVERLAY AUTO CACHE STRING
    "Assets in the user directory's asset_overlay/ replace bundled ones: AUTO (on unless NDEBUG), ON or OFF")
set_property(CACHE QUENCH_ASSET_OVERLAY PROPERTY STRINGS AUTO ON OFF)
# Headless: only the modules without windowing, GPU or SDL (core, physics); SDL is not fetched.
option(QUENCH_HEADLESS "Build only the headless modules" OFF)
# Web builds for a browser (the `web` preset; docs/platforms.md, "Web"): the GPU layer on the browser's WebGPU (the
# native WebGPU backend, src/gpu/webgpu), the app and the examples. Off, an Emscripten build has the headless modules
# only (`wasm-node`).
option(QUENCH_WEB "Emscripten: build the GPU layer, the app and the examples for a browser (experimental)" OFF)
if(EMSCRIPTEN AND NOT QUENCH_WEB)
    set(QUENCH_HEADLESS ON CACHE BOOL "" FORCE)
endif()
# Tracy profiling (cmake/QuenchTracy.cmake, docs/performance.md): its client in the engine and the QUENCH_PROFILE_*
# macros of include/quench/core/Profile.h, which compile to nothing when it is off.
option(QUENCH_TRACY "Profile with Tracy (its on-demand client in the engine)" OFF)
option(QUENCH_TRACY_MEMORY "With QUENCH_TRACY: Tracy tracks allocations through operator new and delete" OFF)
if(EMSCRIPTEN AND QUENCH_TRACY)
    message(STATUS "QUENCH_TRACY is off in WebAssembly builds: Tracy's client needs threads and TCP sockets")
    set(QUENCH_TRACY OFF CACHE BOOL "" FORCE)
endif()
include(CMakeDependentOption)
cmake_dependent_option(QUENCH_TRACY_TOOLS "With QUENCH_TRACY: build tracy-capture and tracy-csvexport" ON
                       "QUENCH_TRACY;NOT CMAKE_CROSSCOMPILING" OFF)

include(cmake/QuenchTargets.cmake)
include(cmake/Dependencies.cmake)
if(QUENCH_TRACY)
    include(cmake/QuenchTracy.cmake)
endif()
include(cmake/QuenchShaders.cmake)
include(cmake/QuenchGame.cmake)

# ------------------------------------------------------------------ core
# Headless: no SDL, no GPU. Result, assertions, logging, fixed-step clock, JSON, file system, number parsing, thread
# priority, the job system (enkiTS).
add_library(quench_core STATIC
    src/core/Assert.cpp
    src/core/FileSystem.cpp
    src/core/Jobs.cpp
    src/core/Json.cpp
    src/core/Log.cpp
    src/core/Parse.cpp
    src/core/Thread.cpp)
quench_configure_target(quench_core)
target_link_libraries(quench_core PRIVATE quench_enkits)
if(QUENCH_TRACY)
    target_sources(quench_core PRIVATE src/core/Profile.cpp)
    target_compile_definitions(quench_core PUBLIC QUENCH_TRACY=1)
    target_link_libraries(quench_core PUBLIC quench_tracy)
    if(QUENCH_TRACY_MEMORY)
        target_compile_definitions(quench_core PRIVATE QUENCH_TRACY_MEMORY=1)
    endif()
endif()
if(QUENCH_ASSERTS STREQUAL "ON")
    target_compile_definitions(quench_core PUBLIC QUENCH_ENABLE_ASSERTS=1)
elseif(QUENCH_ASSERTS STREQUAL "OFF")
    target_compile_definitions(quench_core PUBLIC QUENCH_ENABLE_ASSERTS=0)
endif()

# ------------------------------------------------------------------ physics
# Headless: Jolt Physics wrapper.
add_library(quench_physics STATIC src/physics/BoatDynamics.cpp src/physics/Buoyancy.cpp src/physics/HullSlam.cpp
                                  src/physics/JoltJobSystem.cpp
                                  src/physics/PhysicsWorld.cpp src/physics/WindDrag.cpp)
quench_configure_target(quench_physics)
target_link_libraries(quench_physics PUBLIC quench_core quench_glm Jolt)
if(EMSCRIPTEN)
    # Single-threaded, Jolt runs its jobs nested on the stack of step(): Emscripten's 64 KB default overflows (found by
    # the wasm-node tests). 1 MB is what Jolt links its own WebAssembly programs with.
    target_link_options(quench_physics INTERFACE -sSTACK_SIZE=1048576)
endif()

# ------------------------------------------------------------------ assets
# Headless: asset IDs, the asset manager (cache, budgets, loads on the job system, hot reload), cooked KTX2 textures
# (also Basis Universal, transcoded at load time) and models, streaming by distance. GPU resources for textures and
# models are quench_render's (SceneAssets).
add_library(quench_assets STATIC
    src/assets/AssetId.cpp
    src/assets/AssetManager.cpp
    src/assets/Basis.cpp
    src/assets/Model.cpp
    src/assets/StreamingGrid.cpp
    src/assets/Tangents.cpp
    src/assets/Texture.cpp)
quench_configure_target(quench_assets)
target_link_libraries(quench_assets PUBLIC quench_core quench_glm PRIVATE quench_xxhash quench_meshoptimizer
                                                                          quench_bc7decomp quench_mikktspace
                                                                          quench_basisu_transcoder)

# ------------------------------------------------------------------ audio
# Headless: the mixer (buses, voices, streams, 3D sound), sounds as assets, WAV writing and signal analysis, and the
# microphone's recording side (ring, resampler, meter, limit; the fake source). The device (miniaudio's playback and
# capture APIs, the microphone permission and the iOS audio session) is quench_audio_device below.
add_library(quench_audio STATIC
    src/audio/Analysis.cpp
    src/audio/AudioSystem.cpp
    src/audio/Decoder.cpp
    src/audio/Hrtf.cpp
    src/audio/Microphone.cpp
    src/audio/Mixer.cpp
    src/audio/Sound.cpp
    src/audio/Spatial.cpp
    src/audio/VoiceStream.cpp
    src/audio/Wav.cpp
    src/audio/EngineSynth.cpp
    src/audio/WaterFlow.cpp
    src/audio/WeatherAudio.cpp)
quench_configure_target(quench_audio)
target_link_libraries(quench_audio PUBLIC quench_core quench_assets quench_glm PRIVATE quench_miniaudio)

# ------------------------------------------------------------------ animation
# Headless: skeletons, clips and graphs as assets, state machines, blending, events, root motion, IK and foot
# placement, skinning palettes; characters updated in parallel on the job system. ozz-animation underneath.
add_library(quench_animation STATIC
    src/animation/AnimationFile.cpp
    src/animation/AnimationSystem.cpp
    src/animation/Assets.cpp
    src/animation/Build.cpp
    src/animation/Character.cpp
    src/animation/Clip.cpp
    src/animation/Graph.cpp
    src/animation/Ik.cpp
    src/animation/Skeleton.cpp)
quench_configure_target(quench_animation)
target_link_libraries(quench_animation PUBLIC quench_core quench_assets quench_glm
                                       PRIVATE quench_ozz quench_ozz_offline quench_xxhash)

# ------------------------------------------------------------------ navigation
# Headless: navmeshes built tile by tile on the job system (also cooked, as .qnav assets), dynamic obstacles, path
# queries and crowds. Recast & Detour underneath.
add_library(quench_navigation STATIC
    src/navigation/Build.cpp
    src/navigation/Crowd.cpp
    src/navigation/DebugGeometry.cpp
    src/navigation/NavMesh.cpp
    src/navigation/NavMeshAsset.cpp
    src/navigation/NavMeshData.cpp
    src/navigation/NavQuery.cpp)
quench_configure_target(quench_navigation)
target_link_libraries(quench_navigation PUBLIC quench_core quench_assets quench_glm PRIVATE quench_recast quench_xxhash)

# ------------------------------------------------------------------ weather
# Headless: the weather field (cloud coverage and type, precipitation, cirrus) drifting with the wind and evolving,
# cells (a single raining cloud), and its queries. The field's code is shared with the renderer's shaders
# (shaders/quench/WeatherField.h), hence quench_gpu_shaders for its include directory.
add_library(quench_weather STATIC src/weather/Weather.cpp)
quench_configure_target(quench_weather)
target_link_libraries(quench_weather PUBLIC quench_core quench_gpu_shaders quench_glm)

# ------------------------------------------------------------------ particles
# Headless: particle systems (spawns, the CPU simulation) and trails behind moving points, with the curves they follow.
# A particle's motion and look are shared with the renderer's compute pass (shaders/quench/ParticleField.h).
add_library(quench_particles STATIC
    src/particles/Emitter.cpp
    src/particles/Particles.cpp
    src/particles/Path.cpp
    src/particles/Simulation.cpp
    src/particles/Trail.cpp)
quench_configure_target(quench_particles)
target_link_libraries(quench_particles PUBLIC quench_core quench_gpu_shaders quench_glm)

# ------------------------------------------------------------------ water
# Headless: a sea's waves from its state (a wind sea's spectrum, a swell) in cascades, and the surface evaluated on the
# CPU for a game's queries (docs/water.md). A mode's motion is shared with the renderer's compute pass
# (shaders/quench/WaterField.h).
add_library(quench_water STATIC
    src/water/Shelter.cpp
    src/water/Surf.cpp
    src/water/Surface.cpp
    src/water/Waves.cpp)
quench_configure_target(quench_water)
target_link_libraries(quench_water PUBLIC quench_core quench_gpu_shaders quench_glm)

# ------------------------------------------------------------------ ecs
# Headless, optional: an entity component system for a game's own objects (docs/ecs.md): a Flecs world with the
# engine's log, no threads of its own, and two ways to run systems that match the game interface (fixedStep, update).
# Nothing else in the engine uses it; engine APIs keep taking plain handles.
add_library(quench_ecs STATIC src/ecs/World.cpp)
quench_configure_target(quench_ecs)
target_link_libraries(quench_ecs PUBLIC quench_core quench_flecs)

# ------------------------------------------------------------------ net
# Headless: asynchronous HTTPS requests and WebSocket connections (docs/net.md), their rules, limits and log, delivered
# on the main thread by Client::update() and WebSocket::update(); the fakes for tests. One platform backend per build:
# NSURLSession on Apple platforms (AppleBackend.cpp and .m, AppleWebSocket.cpp and .m), the browser's fetch in web
# builds (WebBackend.cpp; no WebSocket there), none elsewhere yet (NonePlatform.cpp and NoneWebSocket.cpp, where a
# libcurl or WinHTTP backend would go). Nothing to add for a game: HTTPS needs no Info.plist entry on iOS,
# and EM_JS needs no link option.
add_library(quench_net STATIC src/net/Client.cpp src/net/FakeNetwork.cpp src/net/FakeWebSocket.cpp
                              src/net/NoneBackend.cpp src/net/Rules.cpp src/net/WebSocket.cpp)
if(APPLE)
    target_sources(quench_net PRIVATE src/net/AppleBackend.cpp src/net/AppleBackend.m src/net/AppleWebSocket.cpp
                                      src/net/AppleWebSocket.m)
    target_link_libraries(quench_net PRIVATE "-framework Foundation")
elseif(EMSCRIPTEN AND QUENCH_WEB)
    target_sources(quench_net PRIVATE src/net/WebBackend.cpp src/net/NoneWebSocket.cpp)
else()
    target_sources(quench_net PRIVATE src/net/NonePlatform.cpp src/net/NoneWebSocket.cpp)
endif()
quench_configure_target(quench_net)
target_link_libraries(quench_net PUBLIC quench_core)

# ------------------------------------------------------------------ assistant
# Headless: a client for OpenAI-compatible APIs (chat with tool calls, speech-to-text, text-to-speech) on quench_net,
# tools in the shape of MCP's, and the turn that lets a model operate a game through them (docs/assistant.md).
# quench_audio for the speech's MP3 decoder.
add_library(quench_assistant STATIC
    src/assistant/Assistant.cpp
    src/assistant/Chat.cpp
    src/assistant/Live.cpp
    src/assistant/Provider.cpp
    src/assistant/Speech.cpp
    src/assistant/Text.cpp
    src/assistant/Tools.cpp)
quench_configure_target(quench_assistant)
target_link_libraries(quench_assistant PUBLIC quench_core quench_net PRIVATE quench_audio)

# The asset cooker (host tool, tools/cook) and quench_cook_assets().
include(cmake/QuenchCook.cmake)

# ------------------------------------------------------------------ gpu
# Headless: the table type of embedded shaders (quench_add_shaders).
add_library(quench_gpu_shaders INTERFACE)
# shaders/: the engine shader library, also read by C++ for the shared uniform structs (shaders/quench/Shared.h).
target_include_directories(quench_gpu_shaders INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include
                                                        ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
target_compile_features(quench_gpu_shaders INTERFACE cxx_std_20)

if(NOT QUENCH_HEADLESS)
    # The GPU layer: the front end (src/gpu), the SDL GPU backend (src/gpu/sdlgpu) and, on Apple platforms, the native
    # Metal backend (src/gpu/metal). Backend types stay out of the public headers.
    add_library(quench_gpu STATIC
        src/gpu/CommandBuffer.cpp
        src/gpu/Device.cpp
        src/gpu/Format.cpp
        src/gpu/ShaderReload.cpp)
    if(EMSCRIPTEN)
        # A web build has the one backend, the browser's WebGPU (src/gpu/webgpu) through Emscripten's emdawnwebgpu
        # port (<webgpu/webgpu.h>, Dawn's; BSD-3-Clause): the pinned SDL has no WebGPU driver in SDL GPU.
        target_sources(quench_gpu PRIVATE src/gpu/webgpu/WebGpuCommands.cpp src/gpu/webgpu/WebGpuDevice.cpp)
        target_compile_options(quench_gpu PRIVATE --use-port=emdawnwebgpu)
        target_link_options(quench_gpu INTERFACE --use-port=emdawnwebgpu)
    else()
        target_sources(quench_gpu PRIVATE src/gpu/sdlgpu/SdlGpuCommands.cpp src/gpu/sdlgpu/SdlGpuDevice.cpp)
        if(WIN32 AND MSVC)
            # Compile the pinned SDL driver once with private accessors. Leave its checkout untouched.
            set(d3d_source "${sdl3_SOURCE_DIR}/src/gpu/d3d12/SDL_gpu_d3d12.c")
            set_source_files_properties("${d3d_source}" TARGET_DIRECTORY SDL3-static PROPERTIES HEADER_FILE_ONLY TRUE)
            configure_file(src/gpu/sdlgpu/DxrBridge.c.in "${CMAKE_CURRENT_BINARY_DIR}/DxrBridge.c" @ONLY)
            target_sources(SDL3-static PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/DxrBridge.c")
            include(cmake/patches/SdlRayQuery.cmake)
            target_sources(quench_gpu PRIVATE src/gpu/sdlgpu/WindowsRayQueries.cpp)
            target_compile_definitions(quench_gpu PRIVATE QUENCH_WIN_RAY_QUERIES=1)
        endif()
    endif()
    if(APPLE)
        # Objective-C++ with ARC (quench_configure_target): the Metal objects are strong members of plain C++ structs.
        target_sources(quench_gpu PRIVATE src/gpu/sdlgpu/SdlGpuTimingMetal.m src/gpu/metal/MetalCommands.mm
                                          src/gpu/metal/MetalDevice.mm)
        target_link_libraries(quench_gpu PRIVATE "-framework Metal" "-framework QuartzCore" "-framework Foundation")
        # MetalFX (upscaling on the native Metal backend); the iOS Simulator's SDK does not have it.
        if(NOT CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
            target_link_libraries(quench_gpu PRIVATE "-framework MetalFX")
        endif()
    endif()
    quench_configure_target(quench_gpu)
    target_link_libraries(quench_gpu PUBLIC quench_core quench_gpu_shaders PRIVATE SDL3::SDL3-static quench_glm)
    if(APPLE)
        # CommandBuffer::blit on the native Metal backend.
        quench_add_shaders(quench_gpu NAME gpu_blit SOURCE src/gpu/shaders/blit.hlsl
            ENTRIES fullscreen_vs:vertex blit_2d_fs:fragment blit_2d_array_fs:fragment)
    endif()
    # The shader formats every quench_add_shaders() set of this build embeds.
    target_compile_definitions(quench_gpu PRIVATE
        QUENCH_SHADERS_METALLIB=$<AND:$<BOOL:${APPLE}>,$<BOOL:${QUENCH_SHADER_METAL_OK}>>
        QUENCH_SHADERS_MSL=$<AND:$<BOOL:${APPLE}>,$<NOT:$<BOOL:${QUENCH_SHADER_METAL_OK}>>>
        QUENCH_SHADERS_DXIL=$<BOOL:${QUENCH_SHADER_DXC}>)

    # ------------------------------------------------------------------ audio device
    # miniaudio's playback device pulling the mix of quench_audio; on iOS also the audio session (AVAudioSession). The
    # microphone's input: miniaudio's capture device (MicrophoneDevice.cpp), in a browser getUserMedia
    # (MicrophoneWeb.cpp); its permission through AVFoundation on Apple platforms (MicPermissionApple.m).
    add_library(quench_audio_device STATIC src/audio/Device.cpp)
    if(EMSCRIPTEN)
        target_sources(quench_audio_device PRIVATE src/audio/MicrophoneWeb.cpp)
    else()
        target_sources(quench_audio_device PRIVATE src/audio/MicrophoneDevice.cpp)
    endif()
    if(APPLE)
        target_sources(quench_audio_device PRIVATE src/audio/MicPermissionApple.m)
        target_link_libraries(quench_audio_device PRIVATE "-framework AVFoundation" "-framework Foundation")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        target_sources(quench_audio_device PRIVATE src/audio/AudioSessionApple.m)
    endif()
    quench_configure_target(quench_audio_device)
    target_link_libraries(quench_audio_device PUBLIC quench_audio PRIVATE quench_miniaudio)

    # ------------------------------------------------------------------ app
    # The app shell: the game interface, window, lifecycle, input, ImGui, scenarios, captures, and the SDL backends of
    # the core services (files, log). main() itself is in quench_main, linked by quench_add_game().
    add_library(quench_app STATIC
        src/app/App.cpp
        src/app/AppScenario.cpp
        src/app/Capture.cpp
        src/app/DisplayHeadroom.cpp
        src/app/ImGuiRenderer.cpp
        src/app/Input.cpp
        src/app/LoadGovernor.cpp
    src/app/RefreshEstimate.cpp
        src/app/Options.cpp
        src/app/Scenario.cpp
        src/app/ScenarioPoint.cpp
        src/app/SdlFileSystem.cpp
        src/app/SdlLog.cpp
        src/app/ThermalGovernor.cpp
        src/app/ThermalState.cpp
        src/app/UiComposite.cpp)
    if(APPLE)
        target_sources(quench_app PRIVATE src/app/ActivationApple.m src/app/AutoreleasePoolApple.m
                                          src/app/DisplayHeadroomApple.m src/app/ThermalStateApple.m)
        if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
            target_link_libraries(quench_app PRIVATE "-framework UIKit")
        else()
            target_link_libraries(quench_app PRIVATE "-framework AppKit")
        endif()
    endif()
    quench_configure_target(quench_app)
    target_link_libraries(quench_app PUBLIC quench_core quench_assets quench_audio quench_audio_device quench_gpu
                                            quench_glm quench_imgui SDL3::SDL3-static)
    target_compile_definitions(quench_app PRIVATE QUENCH_VERSION="${PROJECT_VERSION}")
    if(EMSCRIPTEN)
        # Emscripten's IDBFS: the default user directory is kept in the browser's IndexedDB (src/app/SdlFileSystem.cpp).
        target_link_options(quench_app INTERFACE -lidbfs.js)
    endif()
    if(QUENCH_ASSET_OVERLAY STREQUAL "ON")
        target_compile_definitions(quench_app PRIVATE QUENCH_ASSET_OVERLAY=1)
    elseif(QUENCH_ASSET_OVERLAY STREQUAL "OFF")
        target_compile_definitions(quench_app PRIVATE QUENCH_ASSET_OVERLAY=0)
    endif()
    quench_add_shaders(quench_app NAME imgui SOURCE src/app/shaders/imgui.hlsl
        ENTRIES imgui_vs:vertex imgui_fs:fragment fullscreen_vs:vertex ui_composite_fs:fragment)

    # ------------------------------------------------------------------ ui
    # A game's interface (docs/ui.md): a canvas of text in the game's fonts, shapes and comic pieces, and widgets
    # that take the app's input (buttons, slots with drag and drop, tips, a touch stick, a focus for the gamepad).
    # Drawn through Dear ImGui's draw lists, which the app renders on every backend.
    add_library(quench_ui STATIC src/ui/Canvas.cpp src/ui/Ui.cpp)
    quench_configure_target(quench_ui)
    target_link_libraries(quench_ui PUBLIC quench_app)

    # ------------------------------------------------------------------ render
    # The retained scene and the standard frame (shadows, HDR pass, sky, fog, TAA, bloom, tone mapping) on quench_gpu.
    add_library(quench_render STATIC
        src/render/BowSpray.cpp
        src/render/Cascades.cpp
        src/render/Clouds.cpp
        src/render/Daylight.cpp
        src/render/Decals.cpp
        src/render/Effects.cpp
        src/render/MeshBuilder.cpp
        src/render/Particles.cpp
        src/render/PathTracer.cpp
        src/render/Projection.cpp
        src/render/Rain.cpp
        src/render/RayTracing.cpp
        src/render/Renderer.cpp
        src/render/Scene.cpp
        src/render/SceneAssets.cpp
        src/render/ClusterLod.cpp
        src/render/MeshStream.cpp
        src/render/SceneParticles.cpp
        src/render/ScreenSpace.cpp
        src/render/SkyAir.cpp
        src/render/SkyCube.cpp
        src/render/SunGlare.cpp
        src/render/EyeAdaptation.cpp
        src/render/TemporalFilter.cpp
        src/render/ToneMap.cpp
        src/render/Surf.cpp
        src/render/Water.cpp)
    quench_configure_target(quench_render)
    if(MSVC)
        # stable_sort needs aligned temporary storage for the renderer's light candidates.
        target_compile_definitions(quench_render PRIVATE _ENABLE_EXTENDED_ALIGNED_STORAGE)
    endif()
    target_link_libraries(quench_render PUBLIC quench_core quench_assets quench_gpu quench_gpu_shaders quench_glm
                                               quench_particles quench_weather quench_water PRIVATE quench_meshoptimizer)
    quench_add_shaders(quench_render NAME render_frame SOURCE src/render/shaders/frame.hlsl
        ENTRIES fullscreen_vs:vertex shadow_vs:vertex shadow_fs:fragment depth_vs:vertex depth_copy_fs:fragment sky_fs:fragment
                sky_face_fs:fragment velocity_fs:fragment velocity_front_fs:fragment velocity_obj_vs:vertex velocity_skin_vs:vertex velocity_obj_fs:fragment
                velocity_cutout_fs:fragment taa_fs:fragment steady_fs:fragment bloom_down_fs:fragment bloom_up_fs:fragment tonemap_fs:fragment
                tonemap_far_fs:fragment eye_fs:fragment fxaa_fs:fragment)
    # The sun's glare in the lens (RenderSettings::sunGlare).
    quench_add_shaders(quench_render NAME render_glare SOURCE src/render/shaders/glare.hlsl
        ENTRIES glare_visible_fs:fragment glare_fs:fragment)
    quench_add_shaders(quench_render NAME render_standard SOURCE src/render/shaders/standard.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment surface_basic_fs:fragment surface_local_shadows_fs:fragment
                surface_solid_fs:fragment surface_solid_basic_fs:fragment surface_solid_local_shadows_fs:fragment
                surface_shadow_fs:fragment surface_transmittance_fs:fragment surface_gbuffer_fs:fragment)
    quench_add_shaders(quench_render NAME render_cluster_lod SOURCE src/render/shaders/cluster_lod.hlsl
        ENTRIES cluster_lod_cs:compute)
    quench_add_shaders(quench_render NAME render_visibility SOURCE src/render/shaders/visibility.hlsl
        ENTRIES visibility_vs:vertex visibility_fs:fragment visibility_reset_cs:compute
                visibility_mark_cs:compute visibility_filter_cs:compute)
    # WebGPU uses the portable cluster cut. Native indexed lists need device-scope barriers.
    if(NOT EMSCRIPTEN)
        quench_add_shaders(quench_render NAME render_driven SOURCE src/render/shaders/driven.hlsl
            ENTRIES driven_select_cs:compute driven_measure_cs:compute driven_scan_cs:compute
                    driven_pack_cs:compute driven_depth_cs:compute driven_reduce_cs:compute
                    driven_pages_cs:compute driven_pages_clear_cs:compute)
    endif()
    quench_add_shaders(quench_render NAME render_clusters SOURCE src/render/shaders/clusters.hlsl ENTRIES clusters_cs:compute)
    quench_add_shaders(quench_render NAME render_skin SOURCE src/render/shaders/skin.hlsl ENTRIES skin_cs:compute skin_morph_cs:compute)
    # The screen-space effects (ambient occlusion and reflections where nothing is traced, or where a game asks for
    # them).
    quench_add_shaders(quench_render NAME render_screenspace SOURCE src/render/shaders/screenspace.hlsl
        ENTRIES ss_gtao_fs:fragment ss_gtao_temporal_fs:fragment ss_gtao_blur_fs:fragment ss_reflect_fs:fragment
            ss_reflect_resolve_fs:fragment ss_bounce_fs:fragment ss_bounce_resolve_fs:fragment)
    # The local lights' shadow maps read in screen space (frames where an area light has maps).
    quench_add_shaders(quench_render NAME render_localshadow SOURCE src/render/shaders/localshadow.hlsl
        ENTRIES local_shadow_fs:fragment local_shadow_blur_fs:fragment)
    # The clouds (RenderSettings::clouds, docs/weather.md): the weather map, their shadow, the volumetric march and
    # its accumulation, the sky with the clouds, the clouds over the scene's surfaces, the 2D layer, the sky cube's
    # faces; their noise, drawn once.
    quench_add_shaders(quench_render NAME render_clouds SOURCE src/render/shaders/clouds.hlsl
        ENTRIES weather_map_fs:fragment cloud_heaps_fs:fragment cloud_heap_solid_fs:fragment
                cloud_shadow_fs:fragment cloud_shadow_layer_fs:fragment
                cloud_march_fs:fragment cloud_temporal_fs:fragment sky_clouds_fs:fragment sky_layer_fs:fragment
                sky_cube_fs:fragment sky_cube_layer_fs:fragment clouds_over_fs:fragment
                clouds_over_layer_fs:fragment cloud_layer_where_fs:fragment)
    quench_add_shaders(quench_render NAME render_cloudnoise SOURCE src/render/shaders/cloudnoise.hlsl
        ENTRIES cloud_noise_fs:fragment cloud_noise_level_fs:fragment)
    # The rain and snow (RenderSettings::rain, snow): their occlusion map into the weather maps, the drops' streaks
    # and splashes, the snow's flakes, the shafts and the rainbow (marched, smoothed, upsampled).
    quench_add_shaders(quench_render NAME render_rain SOURCE src/render/shaders/rain.hlsl
        ENTRIES rain_memory_fs:fragment rain_map_fs:fragment rain_streak_vs:vertex rain_streak_fs:fragment rain_splash_vs:vertex
                rain_splash_fs:fragment rain_flake_vs:vertex rain_flake_fs:fragment rain_shafts_fs:fragment
                rain_shafts_blur_fs:fragment rain_shafts_up_fs:fragment)
    # The particles and trails (Scene::addParticles, addTrail; docs/particles.md): the step on the GPU, the particles'
    # and the trails' draws.
    quench_add_shaders(quench_render NAME render_particles SOURCE src/render/shaders/particles.hlsl
        ENTRIES particle_step_cs:compute particle_vs:vertex particle_fs:fragment trail_vs:vertex trail_fs:fragment)
    quench_add_shaders(quench_render NAME render_bow_spray SOURCE src/render/shaders/bow_spray.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment surface_basic_fs:fragment surface_local_shadows_fs:fragment)
    # The water (Scene::setWater; docs/water.md): its waves on the GPU (the spectrum at a time, the inverse FFT's
    # stages, the cascades' textures), the copies of what is behind it and its surface.
    quench_add_shaders(quench_render NAME render_water SOURCE src/render/shaders/water.hlsl
        ENTRIES water_spectrum_cs:compute water_fft_cs:compute water_resolve_fs:fragment water_copy_fs:fragment
                water_bed_fs:fragment water_shore_rows_fs:fragment water_shore_fs:fragment
                water_wake_fs:fragment water_trail_fs:fragment water_surf_fs:fragment water_stone_fs:fragment
                water_under_fs:fragment water_near_fs:fragment water_motion_fs:fragment
                water_light_vs:vertex water_light_fs:fragment
                water_vs:vertex water_fs:fragment water_hull_fs:fragment water_bounded_fs:fragment)
    # The water that blows throw into the air (Scene::burstWater): the march through its sheet and mist, and the light on
    # the sum of them.
    quench_add_shaders(quench_render NAME render_surf SOURCE src/render/shaders/surf.hlsl
        ENTRIES surf_burst_vs:vertex surf_sum_fs:fragment surf_shade_fs:fragment surf_drop_vs:vertex
                surf_drop_fs:fragment)
    # Ray tracing (gpu::Caps::rayTracing): the rayquery entries need DXC (cmake/QuenchDxc.cmake); without it the sets
    # have the other entries only and the renderer uses the shadow maps and the sky's light.
    quench_add_shaders(quench_render NAME render_raytrace SOURCE src/render/shaders/raytrace.hlsl
        ENTRIES rt_shadow_fs:fragment:rayquery rt_shadow_local_fs:fragment:rayquery
                rt_water_shadow_fs:fragment:rayquery rt_denoise_fs:fragment
                rt_sun_mask_fs:fragment)
    quench_add_shaders(quench_render NAME render_raylight SOURCE src/render/shaders/raylight.hlsl
        ENTRIES rt_reflect_fs:fragment:rayquery rt_indirect_fs:fragment:rayquery rt_probe_trace_fs:fragment:rayquery
                pt_fs:fragment:rayquery rt_reflect_maps_fs:fragment:rayquery rt_indirect_maps_fs:fragment:rayquery
                rt_probe_trace_maps_fs:fragment:rayquery pt_maps_fs:fragment:rayquery
                pt_live_fs:fragment:rayquery pt_live_maps_fs:fragment:rayquery
                rt_water_fs:fragment:rayquery rt_water_maps_fs:fragment:rayquery
                rt_gather_fs:fragment:rayquery rt_gather_maps_fs:fragment:rayquery
                rt_probe_data_fs:fragment rt_probe_irradiance_fs:fragment rt_probe_distance_fs:fragment
                rt_mirror_mask_fs:fragment
                rt_pane_fill_fs:fragment)
    quench_add_shaders(quench_render NAME render_gather SOURCE src/render/shaders/gather.hlsl
        ENTRIES gather_place_fs:fragment gather_project_fs:fragment gather_temporal_fs:fragment
                gather_spatial_fs:fragment gather_resolve_fs:fragment)
    # The leaves of cut-out meshes as solid triangles, for the rays that gather diffuse light.
    quench_add_shaders(quench_render NAME render_rthin SOURCE src/render/shaders/rthin.hlsl
        ENTRIES ray_thin_cs:compute)
    quench_add_shaders(quench_render NAME render_raydenoise SOURCE src/render/shaders/raydenoise.hlsl
        ENTRIES rt_temporal_fs:fragment rt_temporal_deviation_fs:fragment rt_atrous_fs:fragment
                rt_denoise_inputs_fs:fragment)

    # SDL main callbacks (src/app/Main.cpp): an object library, so the symbols land in the game executable.
    add_library(quench_main OBJECT src/app/Main.cpp)
    quench_configure_target(quench_main)
    target_link_libraries(quench_main PUBLIC quench_app)
endif()

# ------------------------------------------------------------------ examples and tests
if(QUENCH_BUILD_EXAMPLES AND NOT QUENCH_HEADLESS)
    add_subdirectory(examples)
endif()
if(QUENCH_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
