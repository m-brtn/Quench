# Test files embedded in the test executables, so that the device test app and the web build have them too: a
# function quench::test::<function>() per file returns its bytes.
# quench_embed_test_data(<output .cpp> <directory under tests> <file>:<function>...)
function(quench_embed_test_data output directory)
    set(content "#include <cstdint>\n#include <span>\n\nnamespace quench::test {\n")
    foreach(entry IN LISTS ARGN)
        string(REPLACE ":" ";" entry "${entry}")
        list(GET entry 0 file)
        list(GET entry 1 function)
        file(READ ${CMAKE_CURRENT_SOURCE_DIR}/${directory}/${file} hex HEX)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
        string(APPEND content "std::span<const std::uint8_t> ${function}();\n"
               "std::span<const std::uint8_t> ${function}() {\n    static const std::uint8_t bytes[] = {${bytes}};\n"
               "    return bytes;\n}\n")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     ${CMAKE_CURRENT_SOURCE_DIR}/${directory}/${file})
    endforeach()
    string(APPEND content "} // namespace quench::test\n")
    file(CONFIGURE OUTPUT ${output} CONTENT "${content}" @ONLY)
endfunction()

# The audio tests' decoder files and the assets tests' Basis Universal files.
set(audio_test_data ${CMAKE_CURRENT_BINARY_DIR}/AudioTestData.cpp)
quench_embed_test_data(${audio_test_data} audio/data tone.flac:toneFlac tone.mp3:toneMp3 loop.ogg:loopOgg)
# The assistant tests' streams (tests/assistant/data/README.md).
set(assistant_test_data ${CMAKE_CURRENT_BINARY_DIR}/AssistantTestData.cpp)
quench_embed_test_data(${assistant_test_data} assistant/data parallel_tools.sse:parallelToolsSse
    text_answer.sse:textAnswerSse)
set(basis_test_data ${CMAKE_CURRENT_BINARY_DIR}/BasisTestData.cpp)
quench_embed_test_data(${basis_test_data} assets/data color_etc1s.ktx2:basisColorEtc1s
    alpha_etc1s.ktx2:basisAlphaEtc1s color_uastc.ktx2:basisColorUastc alpha_uastc.ktx2:basisAlphaUastc
    normals_uastc.ktx2:basisNormalsUastc odd_uastc.ktx2:basisOddUastc green_etc1s.ktx2:basisGreenEtc1s
    blue_uastc.ktx2:basisBlueUastc)

# A device build (iOS on an iPhone or iPad) cannot run executables from CTest: the cases that do not need the build
# tree go into one app, quench_device_tests, installed and launched with devicectl (docs/platforms.md).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    quench_add_game(quench_device_tests NAME "Quench Tests" OUTPUT_NAME QuenchTests BUNDLE_ID org.quench.device-tests
        ORIENTATIONS all CUSTOM_MAIN
        SOURCES
            harness/TestMain.cpp
            core/AssertTests.cpp
            core/FileSystemTests.cpp
            core/FixedStepClockTests.cpp
            core/JobsTests.cpp
            core/JsonTests.cpp
            core/LogTests.cpp
            core/ProfileTests.cpp
            core/ResultTests.cpp
            core/ThreadTests.cpp
            physics/BoatDynamicsTests.cpp
            physics/BuoyancyTests.cpp
            physics/HullSlamTests.cpp
            physics/PhysicsWorldTests.cpp
            assets/AssetManagerTests.cpp
            assets/ModelTests.cpp
            assets/StreamingGridTests.cpp
            assets/TextureTests.cpp
            ${basis_test_data}
            audio/AudioTests.cpp
            audio/DeviceTests.cpp
            audio/MicrophoneTests.cpp
            audio/VoiceStreamTests.cpp
            ${audio_test_data}
            animation/AnimationTests.cpp
            navigation/NavigationTests.cpp
            weather/WeatherTests.cpp
            particles/ParticlesTests.cpp
            water/WaterTests.cpp
            net/NetTests.cpp
            net/WebSocketTests.cpp
            assistant/AssistantTests.cpp
            assistant/EventTests.cpp
            assistant/LiveTests.cpp
            assistant/ScrubTests.cpp
            assistant/SpeechTests.cpp
            assistant/StreamTests.cpp
            assistant/ToolsTests.cpp
            ${assistant_test_data}
            app/DisplayHeadroomTests.cpp
            app/InputTests.cpp
            app/LoadGovernorTests.cpp
            app/RefreshEstimateTests.cpp
            app/OptionsTests.cpp
            app/ScenarioPointTests.cpp
            app/ScenarioTests.cpp
            app/SdlFileSystemTests.cpp
            app/SdlLogTests.cpp
            app/ThermalGovernorTests.cpp
            app/ThermalStateTests.cpp
            gpu/DeviceTests.cpp
            gpu/GpuTest.cpp
            gpu/RayTracingTests.cpp
            gpu/RenderTests.cpp
            gpu/ShaderReloadTests.cpp
            gpu/VolumeTests.cpp
            gpu/WindowTests.cpp
            render/MeshStreamTests.cpp
            render/ParticleTests.cpp
            render/RenderMathTests.cpp
            render/RendererTests.cpp
            render/SceneAssetsTests.cpp
            render/SurfRenderTests.cpp
            render/WaterRenderTests.cpp)
    quench_configure_target(quench_device_tests)
    target_include_directories(quench_device_tests PRIVATE harness gpu)
    target_link_libraries(quench_device_tests PRIVATE quench_physics quench_assets quench_audio_device quench_render
                                                      quench_animation quench_navigation quench_particles
                                                      quench_weather quench_water)
    target_compile_definitions(quench_device_tests PRIVATE
        QUENCH_TEST_SDL_MAIN=1
        QUENCH_TEST_METALLIB=$<BOOL:${QUENCH_SHADER_METAL_OK}>)
    quench_add_shaders(quench_device_tests NAME render SOURCE gpu/shaders/render.hlsl
        ENTRIES color_vs:vertex color_fs:fragment fullscreen_vs:vertex uniform_fs:fragment texture_fs:fragment
                rects_vs:vertex scale_cs:compute ray_fs:fragment:rayquery ray_face_fs:fragment:rayquery)
    quench_add_shaders(quench_device_tests NAME render_test SOURCE render/shaders/custom.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment surface_shadow_vs:vertex surface_shadow_fs:fragment
                surface_transmittance_fs:fragment)
    quench_add_shaders(quench_device_tests NAME render_sway SOURCE render/shaders/sway.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment surface_shadow_vs:vertex surface_deform_cs:compute)
    quench_add_shaders(quench_device_tests NAME render_leaf SOURCE render/shaders/leaf.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment surface_gbuffer_fs:fragment)
    quench_add_shaders(quench_device_tests NAME reload_test SOURCE gpu/shaders/reload.hlsl
        ENTRIES reload_vs:vertex reload_fs:fragment)
    quench_add_shaders(quench_device_tests NAME volume SOURCE gpu/shaders/volume.hlsl
        ENTRIES fullscreen_vs:vertex flat_fs:fragment volume_fs:fragment cube_face_fs:fragment cube_sample_fs:fragment)
    return()
endif()

add_library(quench_test_harness STATIC harness/TestMain.cpp)
quench_configure_target(quench_test_harness)
target_include_directories(quench_test_harness PUBLIC harness)
target_compile_definitions(quench_test_harness PRIVATE QUENCH_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp")

# Every test has the label of the module it checks (ctest -L <label>; tools/check.sh quick picks them from the changed
# files): core, physics, assets, audio, animation, navigation, weather, particles, water, ecs, net, assistant, cook, gpu,
# render, app, hello, demo. The variants on Vulkan through MoltenVK also have the label vulkan: tools/check.sh quick leaves them out
# (-LE vulkan), full and release run them.
# quench_add_test_executable(<name> PREFIX <ctest prefix> LABEL <label> SOURCES <file>... LIBS <target>...
#                            [ENVIRONMENT <NAME=value>...])
function(quench_add_test_executable name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "PREFIX;LABEL" "SOURCES;LIBS;ENVIRONMENT")
    add_executable(${name} ${arg_SOURCES})
    quench_configure_target(${name})
    target_link_libraries(${name} PRIVATE quench_test_harness ${arg_LIBS})
    quench_add_test_variant(${name} PREFIX ${arg_PREFIX} LABEL ${arg_LABEL} ENVIRONMENT ${arg_ENVIRONMENT})
endfunction()

# Registers every case of a test executable under PREFIX, run with the given environment. A second call with another
# prefix runs the same cases again (another GPU driver, for example). A case whose output matches FAIL_REGEX fails.
# LAUNCHER: a command that starts each case (and the listing) instead of the emulator, with the executable and its
# arguments after it (tests/net/net_test_server.py --run: the case with a local HTTP server).
# quench_add_test_variant(<name> PREFIX <ctest prefix> LABEL <label>... [ENVIRONMENT <NAME=value>...]
#                         [FAIL_REGEX <regex>] [LAUNCHER <command>...])
function(quench_add_test_variant name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "PREFIX;FAIL_REGEX" "LABEL;ENVIRONMENT;LAUNCHER")
    if(CMAKE_CROSSCOMPILING_EMULATOR MATCHES "simctl" AND arg_ENVIRONMENT)
        # simctl passes only SIMCTL_CHILD_ variables to the process, without the prefix.
        list(TRANSFORM arg_ENVIRONMENT PREPEND SIMCTL_CHILD_)
    endif()
    list(JOIN arg_ENVIRONMENT "|" environment)
    list(JOIN arg_LABEL "|" labels)
    set(emulator "${CMAKE_CROSSCOMPILING_EMULATOR}")
    if(arg_LAUNCHER)
        set(emulator "${arg_LAUNCHER}")
    endif()
    set(list_file ${CMAKE_CURRENT_BINARY_DIR}/${arg_PREFIX}_cases.cmake)
    add_custom_command(TARGET ${name} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:${name}> -DPREFIX=${arg_PREFIX} -DOUTPUT=${list_file}
                -DWORKING_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR} -DSKIP_RETURN_CODE=77 "-DLABEL=${labels}"
                "-DEMULATOR=${emulator}" "-DENVIRONMENT=${environment}"
                "-DFAIL_REGEX=${arg_FAIL_REGEX}" -P ${CMAKE_CURRENT_SOURCE_DIR}/DiscoverTests.cmake
        VERBATIM)
    set(include_file ${CMAKE_CURRENT_BINARY_DIR}/${arg_PREFIX}_include.cmake)
    file(CONFIGURE OUTPUT ${include_file} CONTENT
"if(EXISTS [=[${list_file}]=])
    include([=[${list_file}]=])
else()
    add_test([=[${arg_PREFIX}_NOT_BUILT]=] [=[${arg_PREFIX}_NOT_BUILT]=])
    set_tests_properties([=[${arg_PREFIX}_NOT_BUILT]=] PROPERTIES LABELS [=[${arg_LABEL}]=])
endif()
")
    set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${include_file})
endfunction()

quench_add_test_executable(quench_core_tests PREFIX core LABEL core
    SOURCES
        core/AssertTests.cpp
        core/FileSystemTests.cpp
        core/FixedStepClockTests.cpp
        core/JobsTests.cpp
        core/JsonTests.cpp
        core/LogTests.cpp
        core/ProfileTests.cpp
        core/ResultTests.cpp
        core/ThreadTests.cpp
    LIBS quench_core)

quench_add_test_executable(quench_physics_tests PREFIX physics LABEL physics
    SOURCES physics/BoatDynamicsTests.cpp physics/BuoyancyTests.cpp physics/HullSlamTests.cpp
            physics/PhysicsWorldTests.cpp
    LIBS quench_physics)

quench_add_test_executable(quench_assets_tests PREFIX assets LABEL assets
    SOURCES
        assets/AssetManagerTests.cpp
        assets/ModelTests.cpp
        assets/StreamingGridTests.cpp
        assets/TangentsTests.cpp
        assets/TextureTests.cpp
        ${basis_test_data}
    LIBS quench_assets)

quench_add_test_executable(quench_audio_tests PREFIX audio LABEL audio
    SOURCES audio/AudioTests.cpp audio/MicrophoneTests.cpp audio/VoiceStreamTests.cpp ${audio_test_data}
    LIBS quench_audio)

quench_add_test_executable(quench_animation_tests PREFIX animation LABEL animation
    SOURCES animation/AnimationTests.cpp
    LIBS quench_animation)

quench_add_test_executable(quench_navigation_tests PREFIX navigation LABEL navigation
    SOURCES navigation/NavigationTests.cpp
    LIBS quench_navigation)

quench_add_test_executable(quench_weather_tests PREFIX weather LABEL weather
    SOURCES weather/WeatherTests.cpp
    LIBS quench_weather)

quench_add_test_executable(quench_particles_tests PREFIX particles LABEL particles
    SOURCES particles/ParticlesTests.cpp
    LIBS quench_particles)

quench_add_test_executable(quench_water_tests PREFIX water LABEL water
    SOURCES water/WaterTests.cpp water/ShelterTests.cpp water/SurfTests.cpp
    LIBS quench_water)

quench_add_test_executable(quench_ecs_tests PREFIX ecs LABEL ecs
    SOURCES ecs/EcsTests.cpp
    LIBS quench_ecs)

# quench_net with the fake network (every build); on macOS also the NSURLSession backend against a local HTTP server
# on 127.0.0.1 (tests/net/net_test_server.py starts it for each case; without Python 3 those cases are not
# registered).
quench_add_test_executable(quench_net_tests PREFIX net LABEL net
    SOURCES net/NetTests.cpp net/WebSocketTests.cpp
    LIBS quench_net)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_executable(quench_net_apple_tests net/AppleNetTests.cpp)
        quench_configure_target(quench_net_apple_tests)
        target_link_libraries(quench_net_apple_tests PRIVATE quench_test_harness quench_net)
        quench_add_test_variant(quench_net_apple_tests PREFIX net_apple LABEL net
            LAUNCHER ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/net/net_test_server.py --run)
    endif()
endif()

# quench_assistant with the fake network (every build, the Node.js one included); the MP3 answer is the audio tests'
# tone.
quench_add_test_executable(quench_assistant_tests PREFIX assistant LABEL assistant
    SOURCES
        assistant/AssistantTests.cpp
        assistant/EventTests.cpp
        assistant/LiveTests.cpp
        assistant/ScrubTests.cpp
        assistant/SpeechTests.cpp
        assistant/StreamTests.cpp
        assistant/ToolsTests.cpp
        ${assistant_test_data}
        ${audio_test_data}
    LIBS quench_assistant quench_audio)

# quench_cook (host builds that build the cook themselves): the library's cases, and the command line run twice on the
# demo's sources and its generated character with byte-identical outputs.
if(TARGET quench_cook_lib)
    quench_add_test_executable(quench_cook_tests PREFIX cook LABEL cook
        SOURCES cook/CookTests.cpp
        LIBS quench_cook_lib quench_glm)
    target_compile_definitions(quench_cook_tests PRIVATE QUENCH_TEST_SOURCE_DIR="${Quench_SOURCE_DIR}")
    find_package(Python3 COMPONENTS Interpreter)
    set(_character_args)
    # The demo's two characters for the retargeting cases and its tunnel textures for the Basis Universal comparison,
    # written at build time (without Python the retargeting cases skip and the comparison leaves the tunnel out).
    set(_characters "")
    set(_tunnel "")
    if(Python3_Interpreter_FOUND)
        set(_tunnel ${CMAKE_CURRENT_BINARY_DIR}/tunnel)
        set(_tunnel_files panel_color.png asphalt_color.png puddle.png panel_normal.png panel_mr.png
            asphalt_normal.png asphalt_mr.png plastic_normal.png rubber_normal.png brushed_mr.png)
        list(TRANSFORM _tunnel_files PREPEND ${_tunnel}/)
        add_custom_command(
            OUTPUT ${_tunnel_files}
            COMMAND ${Python3_EXECUTABLE} ${Quench_SOURCE_DIR}/tools/assets/make_demo_tunnel.py ${_tunnel}
            DEPENDS ${Quench_SOURCE_DIR}/tools/assets/make_demo_tunnel.py
            COMMENT "Writing the demo's tunnel textures for quench_cook_tests"
            VERBATIM)
        add_custom_target(quench_cook_test_tunnel DEPENDS ${_tunnel_files})
        add_dependencies(quench_cook_tests quench_cook_test_tunnel)
        set(_character_args -DPYTHON=${Python3_EXECUTABLE}
            -DCHARACTER=${Quench_SOURCE_DIR}/tools/assets/make_demo_character.py)
        set(_characters ${CMAKE_CURRENT_BINARY_DIR}/characters)
        set(_character_files mannequin.gltf mannequin.bin mannequin.anim.json strider.gltf strider.bin
            strider.retarget.json)
        list(TRANSFORM _character_files PREPEND ${_characters}/)
        add_custom_command(
            OUTPUT ${_character_files}
            COMMAND ${Python3_EXECUTABLE} ${Quench_SOURCE_DIR}/tools/assets/make_demo_character.py ${_characters}
            COMMAND ${Python3_EXECUTABLE} ${Quench_SOURCE_DIR}/tools/assets/make_demo_strider.py ${_characters}
            DEPENDS ${Quench_SOURCE_DIR}/tools/assets/make_demo_character.py
                    ${Quench_SOURCE_DIR}/tools/assets/make_demo_strider.py
            COMMENT "Writing the demo's characters for quench_cook_tests"
            VERBATIM)
        add_custom_target(quench_cook_test_characters DEPENDS ${_character_files})
        add_dependencies(quench_cook_tests quench_cook_test_characters)
    endif()
    # The engine's default weather sounds for audio.weather_default_sounds (without Python the case skips).
    if(Python3_Interpreter_FOUND)
        set(_weather_sounds ${CMAKE_CURRENT_BINARY_DIR}/weather_sounds)
        set(_weather_files rain_light.wav rain_heavy.wav rain_far.wav rain_cover.wav)
        list(TRANSFORM _weather_files PREPEND ${_weather_sounds}/)
        add_custom_command(
            OUTPUT ${_weather_files}
            COMMAND ${Python3_EXECUTABLE} ${Quench_SOURCE_DIR}/tools/assets/make_weather_sounds.py ${_weather_sounds}
            DEPENDS ${Quench_SOURCE_DIR}/tools/assets/make_weather_sounds.py
            COMMENT "Writing the default weather sounds for quench_audio_tests"
            VERBATIM)
        add_custom_target(quench_audio_test_weather_sounds DEPENDS ${_weather_files})
        add_dependencies(quench_audio_tests quench_audio_test_weather_sounds)
        target_compile_definitions(quench_audio_tests PRIVATE QUENCH_TEST_WEATHER_SOUNDS_DIR="${_weather_sounds}")
    endif()
    target_compile_definitions(quench_cook_tests PRIVATE QUENCH_TEST_CHARACTER_DIR="${_characters}"
                                                         QUENCH_TEST_TUNNEL_DIR="${_tunnel}")
    add_test(NAME cook_cli COMMAND ${CMAKE_COMMAND} -DCOOK=$<TARGET_FILE:quench_cook>
             -DSOURCES=${Quench_SOURCE_DIR}/examples/demo/assets_src -DSOUNDS=${CMAKE_CURRENT_SOURCE_DIR}/audio/data
             ${_character_args}
             -DOUT=${CMAKE_CURRENT_BINARY_DIR}/tmp/cook_cli -P ${CMAKE_CURRENT_SOURCE_DIR}/CookCli.cmake)
    set_tests_properties(cook_cli PROPERTIES LABELS cook)
    add_dependencies(quench_cook_tests quench_cook)
endif()

quench_add_test_executable(quench_gpu_tests PREFIX gpu LABEL gpu
    SOURCES gpu/ShaderTests.cpp
    LIBS quench_gpu_shaders)
quench_add_shaders(quench_gpu_tests NAME test SOURCE gpu/shaders/test.hlsl
    ENTRIES test_vs:vertex test_fs:fragment test_cs:compute
    INCLUDE_DIRS gpu/shaders/include)
target_compile_definitions(quench_gpu_tests PRIVATE
    QUENCH_TEST_METAL=$<BOOL:${APPLE}>
    QUENCH_TEST_METALLIB=$<BOOL:${QUENCH_SHADER_METAL_OK}>
    QUENCH_TEST_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/quench_shaders/test")

if(NOT QUENCH_HEADLESS)
    quench_add_test_executable(quench_app_tests PREFIX app LABEL app
        SOURCES
            app/DisplayHeadroomTests.cpp
            app/InputTests.cpp
            app/LoadGovernorTests.cpp
            app/RefreshEstimateTests.cpp
            app/OptionsTests.cpp
            app/ScenarioPointTests.cpp
            app/ScenarioTests.cpp
            app/SdlFileSystemTests.cpp
            app/SdlLogTests.cpp
            app/ThermalGovernorTests.cpp
            app/ThermalStateTests.cpp
        LIBS quench_app)

    # The audio device on miniaudio's null backend (no sound), the opt-in default output, the iOS audio session; the
    # microphone's capture device on the null backend (no input opens, no permission prompt).
    quench_add_test_executable(quench_audio_device_tests PREFIX audio_device LABEL audio
        SOURCES audio/DeviceTests.cpp
        LIBS quench_audio_device)

    # Device tests on SDL GPU and the driver SDL picks: Metal on Apple platforms (named, since the native Metal backend
    # is the default there), with the Metal API validation layer.
    set(gpu_environment "")
    if(APPLE)
        set(gpu_environment QUENCH_GPU_BACKEND=sdl MTL_DEBUG_LAYER=1 QUENCH_TEST_GPU_DRIVER=metal)
    endif()
    quench_add_test_executable(quench_gpu_device_tests PREFIX gpu_device LABEL gpu
        SOURCES
            gpu/DeviceTests.cpp
            gpu/GpuTest.cpp
            gpu/RayTracingTests.cpp
            gpu/RenderTests.cpp
            gpu/ShaderReloadTests.cpp
            gpu/VolumeTests.cpp
            gpu/WindowTests.cpp
        LIBS quench_gpu SDL3::SDL3-static quench_glm
        ENVIRONMENT ${gpu_environment})
    quench_add_shaders(quench_gpu_device_tests NAME render SOURCE gpu/shaders/render.hlsl
        ENTRIES color_vs:vertex color_fs:fragment fullscreen_vs:vertex uniform_fs:fragment texture_fs:fragment
                rects_vs:vertex scale_cs:compute ray_fs:fragment:rayquery ray_face_fs:fragment:rayquery)
    quench_add_shaders(quench_gpu_device_tests NAME reload_test SOURCE gpu/shaders/reload.hlsl
        ENTRIES reload_vs:vertex reload_fs:fragment)
    quench_add_shaders(quench_gpu_device_tests NAME volume SOURCE gpu/shaders/volume.hlsl
        ENTRIES fullscreen_vs:vertex flat_fs:fragment volume_fs:fragment cube_face_fs:fragment cube_sample_fs:fragment)
    target_compile_definitions(quench_gpu_device_tests PRIVATE
        QUENCH_TEST_METALLIB=$<BOOL:${QUENCH_SHADER_METAL_OK}>)
    if(NOT CMAKE_CROSSCOMPILING)
        # The shader hot reload case reads the manifests of this build tree.
        target_compile_definitions(quench_gpu_device_tests PRIVATE QUENCH_TEST_BUILD_DIR="${CMAKE_BINARY_DIR}")
    endif()

    # The same cases on the native Metal backend (src/gpu/metal), with the Metal API validation layer.
    if(APPLE)
        set(metal_native_environment QUENCH_GPU_BACKEND=metal MTL_DEBUG_LAYER=1 QUENCH_TEST_GPU_DRIVER=metal)
        quench_add_test_variant(quench_gpu_device_tests PREFIX gpu_metal_native LABEL gpu
            ENVIRONMENT ${metal_native_environment})
    endif()

    # The same cases on Vulkan through MoltenVK (macOS with Homebrew's vulkan-loader and molten-vk): checks the SPIR-V
    # path, not a real Vulkan driver. SDL_GPU_DRIVER alone selects SDL GPU (a driver the native backend lacks). SDL
    # looks the loader up by bare names, which dlopen does not search for in Homebrew's lib directory.
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        find_library(QUENCH_TEST_VULKAN_LOADER NAMES vulkan.1 PATHS /opt/homebrew/lib /usr/local/lib NO_DEFAULT_PATH)
        find_library(QUENCH_TEST_VULKAN_VALIDATION NAMES VkLayer_khronos_validation
            PATHS /opt/homebrew/lib /usr/local/lib NO_DEFAULT_PATH)
        if(QUENCH_TEST_VULKAN_LOADER)
            set(vulkan_environment SDL_GPU_DRIVER=vulkan SDL_VULKAN_LIBRARY=${QUENCH_TEST_VULKAN_LOADER}
                                   QUENCH_TEST_GPU_DRIVER=vulkan)
            if(QUENCH_TEST_VULKAN_VALIDATION)
                # SDL's debug mode enables the Khronos validation layer when its manifest is installed
                # (vulkan-validationlayers); the manifest names the library without a path, and device creation fails
                # if dlopen cannot find it.
                cmake_path(GET QUENCH_TEST_VULKAN_VALIDATION PARENT_PATH layer_dir)
                list(APPEND vulkan_environment DYLD_FALLBACK_LIBRARY_PATH=${layer_dir}:/usr/local/lib:/usr/lib)
            endif()
            # Without a debug messenger (SDL registers none) the layer prints its messages to stdout.
            quench_add_test_variant(quench_gpu_device_tests PREFIX gpu_vulkan LABEL gpu vulkan
                ENVIRONMENT ${vulkan_environment}
                FAIL_REGEX "Validation (Error|Warning)")
        endif()
    endif()

    # The render module: CPU cases and offscreen renders, on SDL GPU's default driver, on Vulkan through MoltenVK and
    # on the native Metal backend.
    quench_add_test_executable(quench_render_tests PREFIX render LABEL render
        SOURCES
            gpu/GpuTest.cpp
            render/MeshStreamTests.cpp
            render/ParticleTests.cpp
            render/RenderMathTests.cpp
            render/RendererTests.cpp
            render/SceneAssetsTests.cpp
            render/SurfRenderTests.cpp
            render/WaterRenderTests.cpp
            ${basis_test_data}
        LIBS quench_render quench_gpu SDL3::SDL3-static
        ENVIRONMENT ${gpu_environment})
    target_include_directories(quench_render_tests PRIVATE gpu)
    quench_add_shaders(quench_render_tests NAME render_test SOURCE render/shaders/custom.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment surface_shadow_vs:vertex surface_shadow_fs:fragment
                surface_transmittance_fs:fragment)
    quench_add_shaders(quench_render_tests NAME render_sway SOURCE render/shaders/sway.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment surface_shadow_vs:vertex surface_deform_cs:compute)
    quench_add_shaders(quench_render_tests NAME render_local SOURCE render/shaders/local.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment)
    quench_add_shaders(quench_render_tests NAME render_leaf SOURCE render/shaders/leaf.hlsl
        ENTRIES surface_vs:vertex surface_fs:fragment surface_gbuffer_fs:fragment)
    quench_add_ray_hits(quench_render_tests NAME render_test_hits
        SURFACES render/shaders/custom.hlsl render/shaders/leaf.hlsl)
    if(QUENCH_TEST_VULKAN_LOADER)
        quench_add_test_variant(quench_render_tests PREFIX render_vulkan LABEL render vulkan
            ENVIRONMENT ${vulkan_environment}
            FAIL_REGEX "Validation (Error|Warning)")
    endif()
    if(APPLE)
        quench_add_test_variant(quench_render_tests PREFIX render_metal_native LABEL render
            ENVIRONMENT ${metal_native_environment})
    endif()

    # ---------------------------------------------------------------- examples (host builds)
    if(TARGET quench_hello AND NOT CMAKE_CROSSCOMPILING)
        add_executable(quench_image_compare ${Quench_SOURCE_DIR}/tools/imagecompare/ImageCompare.cpp)
        quench_configure_target(quench_image_compare)
        target_link_libraries(quench_image_compare PRIVATE SDL3::SDL3-static)

        # Golden images: tests/golden/<backend>/<device>/<name>.png; the device folder is named after the GPU.
        if(APPLE)
            execute_process(COMMAND sysctl -n machdep.cpu.brand_string OUTPUT_VARIABLE golden_device
                            OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        endif()
        string(TOLOWER "${golden_device}" golden_device)
        string(REGEX REPLACE "[^a-z0-9]+" "-" golden_device "${golden_device}")
        set(QUENCH_GOLDEN_DEVICE "${golden_device}" CACHE STRING
            "Device folder of the golden images (tests/golden/<backend>/<device>)")

        # The apps' checks run offscreen (the default of scripted runs on desktops: a hidden window, no Dock icon, no
        # input from real devices; docs/app.md) and in batches: one app process per GPU backend runs every part of a
        # scenario (`include`), writes each part's capture into its user directory, and a test per part checks the
        # part's lines in the log and compares its capture with the golden image. The batches and the other app runs
        # are registered where the captures are compared (QUENCH_TEST_CAPTURES, Release builds by default); other
        # builds run one smoke run of the demo.
        # The batches and golden images exist for the Mac's backends only.
        if(CMAKE_BUILD_TYPE STREQUAL "Release" AND APPLE)
            set(captures_default ON)
        else()
            set(captures_default OFF)
        endif()
        option(QUENCH_TEST_CAPTURES "Register the apps' batch runs and golden image checks" ${captures_default})
        set(capture_dir ${CMAKE_CURRENT_BINARY_DIR}/captures)
        # The app runs start after the other tests (CTest starts the costliest first): beside the GPU device and
        # render tests their frames wait for a shared GPU (the Metal batch: 9.6 s beside the headless tests, 21 s
        # beside the GPU tests, 53 s in a full run where it started first; 2026-11-06).
        set(app_run_cost 0.001)

        # quench_add_batch(<prefix> <suffix> APP <target> SCRIPT <file> BACKEND <golden backend>
        #                  GPU <gpu backend>:<driver> ARGS <arg>... [ENVIRONMENT <NAME=value>...] [FAIL_REGEX <regex>]
        #                  PARTS <file>[:<golden>...]...)
        # registers <prefix>_batch_<suffix> (the run, in captures/<prefix>_batch_<suffix>/; it fails unless the device
        # runs on GPU, `sdl:metal` or `metal:metal` for example, so no backend loses its run to a fallback) and per part
        # <prefix>_<file>_<suffix>: the part <file>.txt passed its checks and each of its captures <golden>.png matches
        # tests/golden/<backend>/<device>/<golden>.png. All have the label <prefix>, and vulkan for the suffix vulkan.
        function(quench_add_batch prefix suffix)
            cmake_parse_arguments(PARSE_ARGV 2 arg "" "APP;SCRIPT;BACKEND;GPU;FAIL_REGEX" "ARGS;ENVIRONMENT;PARTS")
            string(REPLACE ":" ";" gpu "${arg_GPU}")
            list(GET gpu 0 gpu_backend)
            list(GET gpu 1 gpu_driver)
            set(batch ${prefix}_batch_${suffix})
            set(labels ${prefix})
            if(suffix STREQUAL "vulkan")
                list(APPEND labels vulkan)
            endif()
            set(dir ${capture_dir}/${batch})
            list(JOIN arg_ARGS "|" args)
            list(JOIN arg_ENVIRONMENT "|" environment)
            add_test(NAME ${batch} COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:${arg_APP}> "-DARGS=${args}"
                     -DSCRIPT=${arg_SCRIPT} "-DENVIRONMENT=${environment}" -DUSER_DIR=${dir} -DLOG=${dir}.log
                     -DGPU_BACKEND=${gpu_backend} -DGPU_DRIVER=${gpu_driver}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/RunBatch.cmake)
            set_tests_properties(${batch} PROPERTIES FIXTURES_SETUP ${batch} LABELS "${labels}" COST ${app_run_cost})
            # Each demo checks allocator growth over three rounds. Keep the driver batches apart during this
            # measurement. The per-capture comparisons can still run concurrently.
            if(prefix STREQUAL "demo")
                set_tests_properties(${batch} PROPERTIES RESOURCE_LOCK quench_demo_memory)
            endif()
            if(arg_FAIL_REGEX)
                set_tests_properties(${batch} PROPERTIES FAIL_REGULAR_EXPRESSION "${arg_FAIL_REGEX}")
            endif()
            foreach(part IN LISTS arg_PARTS)
                string(REPLACE ":" ";" part "${part}")
                list(POP_FRONT part file)
                set(capture_args "")
                if(part)
                    set(captures "")
                    set(goldens "")
                    foreach(golden IN LISTS part)
                        list(APPEND captures ${dir}/${golden}.png)
                        list(APPEND goldens
                             ${Quench_SOURCE_DIR}/tests/golden/${arg_BACKEND}/${QUENCH_GOLDEN_DEVICE}/${golden}.png)
                    endforeach()
                    list(JOIN captures "|" captures)
                    list(JOIN goldens "|" goldens)
                    set(capture_args "-DCAPTURE=${captures}" "-DGOLDEN=${goldens}"
                        -DCOMPARE=$<TARGET_FILE:quench_image_compare>)
                endif()
                add_test(NAME ${prefix}_${file}_${suffix} COMMAND ${CMAKE_COMMAND} -DLOG=${dir}.log -DPART=${file}.txt
                         ${capture_args} -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckPart.cmake)
                set_tests_properties(${prefix}_${file}_${suffix} PROPERTIES FIXTURES_REQUIRED ${batch}
                                     LABELS "${labels}" SKIP_REGULAR_EXPRESSION "QUENCH_SKIP")
            endforeach()
        endfunction()

        # The hello example: its frame at 1 s against the golden image, the input, perf region and fake microphone
        # checks, on SDL GPU's Metal driver, on the native Metal backend (the same golden image) and on Vulkan through
        # MoltenVK (--gpu-driver vulkan selects SDL GPU). Every backend is named: the default depends on the platform.
        if(QUENCH_TEST_CAPTURES)
            set(hello_args --window 640x360 --frame-size 1280x720 --gpu-debug)
            set(hello_parts frame:hello input perf mic)
            set(hello_script ${Quench_SOURCE_DIR}/examples/hello/scenarios/check.txt)
            quench_add_batch(hello metal APP quench_hello SCRIPT ${hello_script} BACKEND metal GPU sdl:metal
                ARGS ${hello_args} --gpu-backend sdl ENVIRONMENT MTL_DEBUG_LAYER=1 PARTS ${hello_parts})
            quench_add_batch(hello metal_native APP quench_hello SCRIPT ${hello_script} BACKEND metal GPU metal:metal
                ARGS ${hello_args} --gpu-backend metal ENVIRONMENT MTL_DEBUG_LAYER=1 PARTS ${hello_parts})
            if(QUENCH_TEST_VULKAN_LOADER)
                quench_add_batch(hello vulkan APP quench_hello SCRIPT ${hello_script} BACKEND vulkan GPU sdl:vulkan
                    ARGS ${hello_args} --gpu-driver vulkan ENVIRONMENT ${vulkan_environment}
                    FAIL_REGEX "Validation (Error|Warning)" PARTS ${hello_parts})
            endif()
        endif()
        # Runs without a script start as interactive ones: --offscreen keeps the window and the Dock icon away until
        # the bad flag ends the run.
        add_test(NAME hello_version COMMAND quench_hello --offscreen --version)
        set_tests_properties(hello_version PROPERTIES PASS_REGULAR_EXPRESSION "^Quench Hello ${PROJECT_VERSION}\n$")
        add_test(NAME hello_bad_argument COMMAND quench_hello --offscreen --no-such-option)
        add_test(NAME hello_bad_flag_value COMMAND quench_hello --offscreen --quit-after soon)
        set_tests_properties(hello_bad_argument hello_bad_flag_value PROPERTIES WILL_FAIL TRUE)
        set_tests_properties(hello_version hello_bad_argument hello_bad_flag_value PROPERTIES LABELS hello)
        # QUENCH_TRACY with its tools: an offscreen run of hello recorded by tracy-capture and exported
        # (tools/tracy_capture.py, docs/performance.md): its frame and pass zones, a plot and, on the native Metal
        # backend, the GPU zones of its timed ranges.
        if(TARGET quench_tracy_capture)
            find_package(Python3 COMPONENTS Interpreter)
            if(Python3_Interpreter_FOUND)
                set(tracy_args --expect app.frame --expect app.render --expect pass.game --expect app.frame_ms)
                set(tracy_backend "")
                if(APPLE)
                    list(APPEND tracy_args --expect-gpu game)
                    set(tracy_backend --gpu-backend metal)
                endif()
                add_test(NAME hello_tracy_capture
                         COMMAND ${Python3_EXECUTABLE} ${Quench_SOURCE_DIR}/tools/tracy_capture.py
                                 --build-dir ${CMAKE_BINARY_DIR} --output ${capture_dir}/hello_tracy ${tracy_args} --
                                 $<TARGET_FILE:quench_hello> ${tracy_backend} --frame-size 640x360 --quit-after 3
                                 --audio-device null)
                set_tests_properties(hello_tracy_capture PROPERTIES LABELS hello COST ${app_run_cost})
            endif()
        endif()

        if(TARGET quench_squall)
            add_test(NAME squall_storm COMMAND quench_squall --frame-size 640x360
                --user-dir ${capture_dir}/squall --script ${Quench_SOURCE_DIR}/examples/squall/scenarios/storm.txt)
            set_tests_properties(squall_storm PROPERTIES LABELS squall FAIL_REGULAR_EXPRESSION "FAIL line"
                                 COST ${app_run_cost})
            # The settings menu: quality, render scale, the graphics details, weather and time of day.
            add_test(NAME squall_settings COMMAND quench_squall --frame-size 640x360
                --user-dir ${capture_dir}/squall_settings
                --script ${Quench_SOURCE_DIR}/examples/squall/scenarios/settings.txt)
            set_tests_properties(squall_settings PROPERTIES LABELS squall FAIL_REGULAR_EXPRESSION "FAIL line"
                                 COST ${app_run_cost})
            # The start options, which a switch of the GPU backend in the menu starts the game again with, on SDL
            # GPU: a preset with two of its details changed.
            add_test(NAME squall_options COMMAND quench_squall --frame-size 640x360 --gpu-backend sdl
                --quality medium --render-scale 0.75 --graphics foliage=low,reflections=sky --weather rain --time day
                --shot 3 --menu
                --user-dir ${capture_dir}/squall_options
                --script ${Quench_SOURCE_DIR}/examples/squall/scenarios/options.txt)
            set_tests_properties(squall_options PROPERTIES LABELS squall FAIL_REGULAR_EXPRESSION "FAIL line"
                                 COST ${app_run_cost})
        endif()

        if(TARGET quench_demo)
            # The engine demo (docs/demo.md, "Checks"): batch.txt (ending in cycle.txt) on SDL GPU's Metal driver and on
            # Vulkan through MoltenVK, batch_native.txt (ray tracing itself instead of its fallbacks, and cycle.txt) on
            # the native Metal backend, which compares with the Metal golden images except for ray tracing's and the
            # tunnel's own (demo_raytracing_native, demo_tunnel_native, demo_tunnel_motion_native: the tunnel in motion,
            # demo_raytracing_mirror_native: the checker's own function in the mirror, demo_raytracing_probes_native:
            # the probe grid's cascades, relocation and classification; parts added later come last,
            # so that no other capture moves in the frame sequence). The tunnel's path tracer part
            # (tunnel_path) writes its capture without a golden image: 1.3 MB of noise at 256 samples; the render tests
            # check the path tracer's area lights by numbers.
            # A part with a golden name ends in a capture: the sections without the demo's windows, demo_ui and the
            # compact layouts with them.
            set(demo_scenarios ${Quench_SOURCE_DIR}/examples/demo/scenarios)
            set(demo_parts materials:demo_materials shadows:demo_shadows sky:demo_sky post:demo_post hdr:demo_hdr
                hdr_on:demo_hdr_on physics:demo_physics input:demo_input assets:demo_assets audio:demo_audio
                animation:demo_animation animation_blend2d:demo_animation_blend2d animation_lod
                animation_skinning:demo_animation_skinning:demo_animation_skinning_dq
                animation_retarget:demo_animation_retarget animation_blendshapes:demo_animation_blendshapes
                ui:demo_ui compact_portrait:demo_compact_portrait
                compact_landscape:demo_compact_landscape menu audio_tone audio_engines helm_audio audio_flyby audio_music audio_reverb
                audio_hrtf heat assets_basis navigation:demo_navigation
                weather:demo_weather:demo_weather_sunset:demo_weather_layer
                rain:demo_rain:demo_rain_rainbow:demo_rain_shelter
                snow:demo_snow:demo_snow_building:demo_snow_thaw:demo_snow_sky
                wind:demo_wind_calm:demo_wind:demo_wind_gust:demo_wind_flash physics_wind
                particles:demo_particles:demo_particles_fire load ecs:demo_ecs lights:demo_lights hud:demo_hud
                decals:demo_decals water:demo_water:demo_water_sea music:demo_music
                assistant:demo_assistant clusters:demo_clusters:demo_clusters_full)
            set(demo_args --window 960x540 --gpu-debug --hdr-headroom 4)
            if(QUENCH_TEST_CAPTURES)
                quench_add_batch(demo metal APP quench_demo SCRIPT ${demo_scenarios}/batch.txt BACKEND metal
                    GPU sdl:metal ARGS ${demo_args} --gpu-backend sdl ENVIRONMENT MTL_DEBUG_LAYER=1
                    PARTS ${demo_parts} raytracing_fallback:demo_raytracing tunnel_fallback:demo_tunnel
                    tunnel_motion_fallback raytracing_maps:demo_raytracing_maps
                    raytracing_screen:demo_raytracing_screen tunnel_maps:demo_tunnel_maps cycle)
                if(APPLE)
                    quench_add_batch(demo metal_native APP quench_demo SCRIPT ${demo_scenarios}/batch_native.txt
                        BACKEND metal GPU metal:metal ARGS ${demo_args} --gpu-backend metal
                        ENVIRONMENT MTL_DEBUG_LAYER=1
                        PARTS ${demo_parts} raytracing:demo_raytracing_native tunnel:demo_tunnel_native tunnel_path
                        cycle tunnel_motion:demo_tunnel_motion_native raytracing_mirror:demo_raytracing_mirror_native
                        raytracing_probes:demo_raytracing_probes_native)
                endif()
                if(QUENCH_TEST_VULKAN_LOADER)
                    quench_add_batch(demo vulkan APP quench_demo SCRIPT ${demo_scenarios}/batch.txt BACKEND vulkan
                        GPU sdl:vulkan ARGS ${demo_args} --gpu-driver vulkan ENVIRONMENT ${vulkan_environment}
                        FAIL_REGEX "Validation (Error|Warning)" PARTS ${demo_parts} raytracing_fallback:demo_raytracing
                        tunnel_fallback:demo_tunnel tunnel_motion_fallback raytracing_maps:demo_raytracing_maps
                        raytracing_screen:demo_raytracing_screen tunnel_maps:demo_tunnel_maps cycle)
                endif()
                # The tour (started by its flag), the check mode, the settings and benchmark-all with their files in a
                # fresh user directory (they need runs of their own).
                add_test(NAME demo_tour COMMAND quench_demo --window 960x540 --tour 0.1
                         --script ${demo_scenarios}/tour.txt)
                set_tests_properties(demo_tour PROPERTIES FAIL_REGULAR_EXPRESSION "FAIL line" LABELS demo
                                     COST ${app_run_cost})
                foreach(kind checks settings benchmark)
                    add_test(NAME demo_${kind} COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:quench_demo>
                             -DSCENARIOS=${demo_scenarios} -DUSER_DIR=${CMAKE_CURRENT_BINARY_DIR}/demo_user/${kind}
                             -DKIND=${kind} -P ${CMAKE_CURRENT_SOURCE_DIR}/DemoUserFiles.cmake)
                    set_tests_properties(demo_${kind} PROPERTIES LABELS demo COST ${app_run_cost})
                endforeach()
            else()
                # Every section once, offscreen (with assertions in Debug builds, under the sanitizers in theirs): on
                # Apple platforms on SDL GPU's Metal driver and on the native Metal backend (a fallback from it fails
                # the run), elsewhere on the default.
                set(smoke_runs "demo_smoke:")
                if(APPLE)
                    set(smoke_runs "demo_smoke_metal:sdl" "demo_smoke_metal_native:metal")
                endif()
                foreach(run IN LISTS smoke_runs)
                    string(REPLACE ":" ";" run "${run}")
                    list(GET run 0 name)
                    list(GET run 1 backend)
                    set(backend_args "")
                    if(backend)
                        set(backend_args --gpu-backend ${backend})
                    endif()
                    add_test(NAME ${name} COMMAND quench_demo --window 960x540 ${backend_args}
                             --script ${demo_scenarios}/smoke.txt)
                    set_tests_properties(${name} PROPERTIES
                                         FAIL_REGULAR_EXPRESSION "FAIL line;native Metal backend failed to start"
                                         LABELS demo COST ${app_run_cost})
                endforeach()
            endif()
            add_test(NAME demo_version COMMAND quench_demo --offscreen --version)
            set_tests_properties(demo_version PROPERTIES PASS_REGULAR_EXPRESSION
                                 "^Quench Demo ${PROJECT_VERSION}\n$")
            add_test(NAME demo_bad_section COMMAND quench_demo --offscreen --section nowhere)
            add_test(NAME demo_bad_flag COMMAND quench_demo --offscreen --tour 2 --checks)
            set_tests_properties(demo_bad_section demo_bad_flag PROPERTIES WILL_FAIL TRUE)
            set_tests_properties(demo_version demo_bad_section demo_bad_flag PROPERTIES LABELS demo)
        endif()
    endif()
endif()

# Every public header compiles on its own and twice in a row (#pragma once).
file(GLOB_RECURSE public_headers CONFIGURE_DEPENDS ${Quench_SOURCE_DIR}/include/quench/*.h)
if(QUENCH_HEADLESS)
    list(FILTER public_headers EXCLUDE REGEX "/quench/(app|render)/")
endif()
set(header_sources "")
foreach(header IN LISTS public_headers)
    file(RELATIVE_PATH rel ${Quench_SOURCE_DIR}/include ${header})
    string(MAKE_C_IDENTIFIER ${rel} id)
    set(src ${CMAKE_CURRENT_BINARY_DIR}/headers/${id}.cpp)
    file(CONFIGURE OUTPUT ${src} CONTENT "#include <${rel}>\n#include <${rel}>\n")
    list(APPEND header_sources ${src})
endforeach()
add_library(quench_header_check OBJECT ${header_sources})
quench_configure_target(quench_header_check)
target_link_libraries(quench_header_check PRIVATE quench_core quench_physics quench_assets quench_audio
                                                  quench_animation quench_navigation quench_particles
                                                  quench_weather quench_water quench_net quench_assistant
                                                  quench_gpu_shaders quench_ecs)
if(NOT QUENCH_HEADLESS)
    target_link_libraries(quench_header_check PRIVATE quench_app quench_render)
endif()
