# Dependencies

Libraries the engine starts from (the pins of the games) and the planned additions. Licences and capabilities were
checked on 2026-11-04 in the libraries' repositories. All documentation: [index](README.md). The dependency rules
(pinning, permissive licences, `THIRD_PARTY_LICENSES`) are in [AGENTS.md](../AGENTS.md#dependencies).

## Carried over from the games

All are fetched as GitHub archives of a fixed commit with a SHA256 hash. Pinned in the engine so far, with
TrailForge's commits and hashes: Jolt Physics, SDL3, GLM and Dear ImGui (`cmake/Dependencies.cmake`; SDL and ImGui
only when `QUENCH_HEADLESS` is off), the shader toolchain (`cmake/ShaderToolchain.cmake`) and, since stage 6,
meshoptimizer, bc7enc_rdo and stb; stage 6 also pins enkiTS, xxHash and fastgltf, which no game uses (see "Added in
stage 6"); stage 7 pins miniaudio at TrailForge's commit (see "Added in stage 7"). cgltf is not pinned in the engine
(it is replaced by fastgltf in the cooker); its SHA256 is in TrailForge's `cmake/Dependencies.cmake`. The engine builds ImGui with its SDL3 platform backend only and draws it through
`quench::gpu` (`src/app/ImGuiRenderer.cpp`), so ImGui's SDL GPU renderer backend and TrailForge's iOS patch for it are
not needed. GLM is configured with `GLM_FORCE_DEPTH_ZERO_TO_ONE` and `GLM_FORCE_RADIANS`; it is offered under the
Happy Bunny License or MIT, and the engine uses it under MIT.

| Library | Version | Commit | Licence | Used by | Purpose |
|---|---|---|---|---|---|
| SDL3 | 3.4.18 | `829a65d769d935c4852f8159e964312c0957260a` | zlib | both | window, input, audio device, SDL GPU, IO streams |
| Jolt Physics | 5.6.0 | `e77f175595e64cb44218cc9d9d56fc365ad0e36a` | MIT | both | physics |
| Dear ImGui | 1.92.9b | `f1cc2ae15e53a861a874c3034aae6798fde194ab` | MIT | both | debug UI, menus |
| GLM | 1.0.3 | `8d1fd52e5ab5590e2c81768ace50c72bae28f2ed` | MIT | both | math |
| miniaudio | 0.11.25 | `9634bedb5b5a2ca38c1ee7108a9358a4e233f14d` | public domain or MIT-0 | TrailForge; the engine since stage 7 | TrailForge: audio device, WAV reading and offline WAV capture (its mixer is its own); the engine: see "Added in stage 7" |
| cgltf | 1.15 | `360db1a95480fe102ae9c69b27c5d101167ff5ba` | MIT | TrailForge | glTF loading |
| meshoptimizer | 1.3 | `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` | MIT | TrailForge | mesh optimization and simplification |

Patches applied by TrailForge (`cmake/patches/`): `SdlIosSimulator.cmake` (in the iOS Simulator only: skips SDL
GPU's Metal GPU family check and its `setDepthClipMode` calls) and `ImguiIos.cmake` (ImGui's SDL GPU backend uses MSL
source on iOS instead of the macOS metallibs). The engine carries `SdlIosSimulator.cmake` since stage 2 (the same two
changes, ported from TrailForge `0188a3a`); compiled for the Simulator it leaves SDL's `SDLToMetal_DepthClipMode`
unused, which SDL's build reports as one warning. Since 2026-11-07 (stage 13, the clouds' 3D noise) the engine also
carries `SdlVulkan3d.cmake`: SDL GPU's Vulkan driver creates every 3D texture 2D-array compatible
(`VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT`, which only rendering into its slices needs), and MoltenVK's portability
subset has no 2D views of 3D images (`imageView2DOn3DImage`), so the Khronos validation layer reported an error for
any 3D texture, also one that is only sampled; the patch sets the flag for 3D color targets only (the engine renders
into 2D arrays and copies into sampled 3D textures). Since 2026-11-09 (the Windows build) the engine also carries
`SdlLevelSize.cmake`: SDL GPU takes a mip level's size as `size >> level`, 0 for the last levels of a non-square
texture, so its shader blit (Direct3D 12's blits and mipmaps, Metal's blits) divided by 0 and a render pass into such
a level had an empty viewport and scissor (Direct3D 12, Metal) or framebuffer (Vulkan); the patch keeps both at least
1 (`gpu_device.generate_mipmaps` with an 8 x 2 texture failed on Direct3D 12 before it). Since 2026-11-10 the engine
also carries `SdlVulkanDefrag.cmake`: SDL GPU's Vulkan driver defragments its memory at a submit (every submit when
no window is claimed) and moves textures and buffers that another command buffer, acquired and not yet submitted, has
already bound; that command buffer then samples the old image, left in `TRANSFER_SRC_OPTIMAL`
(`VUID-vkCmdDraw-None-09600`, the intermittent `demo_batch_vulkan` failure of 0.12.0 and 0.12.1). The patch counts
the open command buffers and defragments only when no other one is open: the demo's batch on Vulkan through MoltenVK
failed in 3 of 16 parallel runs before it and in none of 24 after it. Reported to SDL as
[libsdl-org/SDL#16685](https://github.com/libsdl-org/SDL/issues/16685) (an issue, not a pull request: SDL takes no
AI-generated code); the patch goes when a release fixes it. Since 2026-12-27 `SdlVulkanVolumes.cmake` goes with it: the
same defragmentation copied every mip level of a 3D texture with the depth of level 0
(`VUID-vkCmdCopyImage-srcOffset-00147`), which the clouds' noise has met since it has mips. SDL's main branch has the
same line, so that patch goes with the next pin. Since 2026-12-24 the engine also carries
`SdlTracking.cmake`: SDL GPU's Direct3D 12 and Vulkan drivers search the whole list of what a command buffer uses at
every bind, which costs milliseconds of a frame with a large scene, more where rays list every mesh of it; the patch
stamps a resource with the number of the last command buffer that listed it. `SdlDescriptorHeaps.cmake`, of the same
day, is for Direct3D 12: SDL looks for room in its shader visible heaps for one descriptor before it writes a table of
up to 16, so that the last table runs past the end of the heap of 2048 samplers, and after a change of heaps it leaves
the tables set before in the heap that is gone. The patch makes room for a whole draw, sets every table again after a
change and uses a table of samplers again when a command buffer has written the same one before.
`SdlVulkanUniforms.cmake` lets a shader on Vulkan read blocks of uniforms of up to 16 KiB: SDL binds the first 4 KiB of
each, and an NVIDIA card reads zeros past them. The list of lights is 10.3 KiB, so no lamp lit anything there; MoltenVK
reads on and hid it. The engine also stopped submitting the rain's cover
readback in a command buffer of its own while the frame's is open (`CommandBuffer::completionFence`). A web build
needs no patch for its canvas: SDL's Emscripten driver measures the canvas at 1 x 1 to learn whether the page sizes
it, and under a page zoom (Safari at 115%) that measures a little under 1, a 0 x 0 window; the app gives the canvas
its CSS size before it creates the window, so SDL takes the page's size (`src/app/App.cpp`). The games are not affected:
TrailForge declares SDL itself (with `SdlIosSimulator.cmake` only) before it fetches the engine, so its SDL is
unchanged (its sampled 3D colour LUT would be valid on Vulkan through MoltenVK with the patch); Ashfall creates no 3D
textures and does not build on the engine. Ashfall has no iOS build and no
patches. Ashfall plays audio through an SDL3 audio stream with sounds synthesized at startup, without miniaudio.

Build-time shader toolchain (host tools, not shipped in the binary):

| Tool | Commit or version | Licence | Purpose |
|---|---|---|---|
| SPIRV-Headers | `29981f65241605e08b0ede4cfeb999fe3b723c6a` | MIT | SPIR-V definitions |
| SPIRV-Tools | `9a49b0883b9b635689a85b5647dbfcb223268151` | Apache-2.0 | legalization of glslang's HLSL output |
| glslang | `168d452a4f460d24b588fed08477a81c44ee27a1` | BSD-3-Clause, BSD-2-Clause, MIT, Apache-2.0 | HLSL -> SPIR-V |
| SPIRV-Cross | `6c09849fe88c48eaed08413aa022aaa136a3a057` | Apache-2.0 | SPIR-V -> MSL |
| DXC | 1.9.2609 (`dxc_2026_09_29.zip`; elsewhere built from source, see "Added in stage 9") | NCSA | HLSL -> DXIL on Windows hosts; HLSL -> SPIR-V for the entries with ray queries on every host |
| `xcrun metal` | Xcode | Apple | MSL -> metallib |
| Emscripten | 6.0.13 (Homebrew, not pinned) | MIT or NCSA; Apache-2.0 (with LLVM exception) parts | the `wasm-node` web check and the `web` build; needs Python 3.10+ |
| Tint | Dawn `66f899221d41dbc6d6257350c4b654a9b375c7f2`, built from source (see "Added for the web build") | BSD-3-Clause; Apache-2.0 and MIT parts | SPIR-V -> WGSL, web builds only |
| Node.js | 26.13.0 (Homebrew, installed with Emscripten) | MIT | runs the WebAssembly tests |
| Vulkan loader, MoltenVK | 1.4.363.0, 1.4.2 (Homebrew `vulkan-loader`, `molten-vk`, not pinned) | Apache-2.0 | the `gpu_vulkan` tests on the Mac |
| Khronos validation layer | 1.4.363.0 (Homebrew `vulkan-validationlayers`, not pinned) | Apache-2.0 | validation in the `gpu_vulkan` tests |

TrailForge's texture and model compiler (`tools/texc`, host tool) also uses stb
(`003501f6d7a8668ce8b6d875e34dd97ad0d5d5b5`) and bc7enc_rdo (`b9438627eef73a1157e84201b6fa6eb2ffd6d9f0`).

## Added in stage 6

The job system, the asset runtime and the asset cooker ([Jobs, assets and the cook](assets.md)). Runtime libraries are
in `cmake/Dependencies.cmake` and listed with their licence texts in `THIRD_PARTY_LICENSES`; the cooker's libraries are
in `cmake/CookToolchain.cmake`: every configure for the host downloads them (also when nothing is cooked; not cross
builds given a `QUENCH_HOST_COOK`, not the web build), and they are built only where something cooks (a
`quench_cook_assets()` call, the cook tests, the `host-tools` preset).

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| enkiTS | 1.12 | `0289cf6ffce86697e1f46cb4eeca1c946bffec71` | zlib | `quench_core` | `quench::JobSystem` (tasks, dependencies, parallel-for); Jolt's jobs |
| xxHash | 0.8.4 | `c87183a77d67f7d37e3d2d1b7eaac5e7c695e4f0` | BSD-2-Clause | `quench_assets` | asset IDs (XXH64 of the path), header only |
| meshoptimizer | 1.3 | `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` (TrailForge's) | MIT | `quench_assets`, `quench_cook` | decoding cooked vertex and index streams; optimization, quantization, LOD simplification and encoding in the cooker |
| bc7enc_rdo | none (commit) | `b9438627eef73a1157e84201b6fa6eb2ffd6d9f0` (TrailForge's) | MIT or public domain; `bc7e.ispc` Apache-2.0 (not used) | `quench_assets` (`bc7decomp.cpp`), `quench_cook` (`bc7enc.cpp`) | BC7 decoding where a device cannot sample BC7; BC7 encoding in the cooker |
| fastgltf | 1.0.0 | `0b800b4a584704f9e9add67c79c4c8732e552787` | MIT | `quench_cook` only | glTF and GLB import |
| simdjson, simdutf | 5.1.0, 9.3.3 | release files, SHA256 checked by fastgltf | Apache-2.0 or MIT | `quench_cook` only | fastgltf's JSON parser and UTF conversion |
| stb (`stb_image.h`) | none (commit) | `003501f6d7a8668ce8b6d875e34dd97ad0d5d5b5` (TrailForge's) | MIT or public domain | `quench_cook` only | PNG and JPEG decoding |

None of the pins of the games changes: TrailForge keeps its own meshoptimizer, stb and bc7enc_rdo pins (the same
commits), Ashfall uses none of these libraries.

## Added in stage 7

Audio ([Audio](audio.md)). One library, in `cmake/Dependencies.cmake`, listed with its licence in
`THIRD_PARTY_LICENSES`; every configure downloads it (headless and web builds included, which use its decoders).

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| miniaudio | 0.11.25 | `9634bedb5b5a2ca38c1ee7108a9358a4e233f14d` (TrailForge's), SHA256 `1a3a79b80fc6f0b0cc155e28b954a598e0ddfa2db64e2afa8466be88c476fa55` | public domain (Unlicense) or MIT-0 | `quench_audio` (decoders), `quench_audio_device` (device API), `quench_cook` (through `quench_audio`) | WAV, FLAC, MP3 and Ogg Vorbis decoding; the playback device (Core Audio on Apple platforms, a null backend for tests) |
| stb_vorbis (in miniaudio's archive) | 1.22 (2021-07-11) | the same archive, `extras/stb_vorbis.c` | MIT or public domain (Unlicense), the reader's choice | `quench_audio` (through miniaudio's Vorbis backend) | Ogg Vorbis decoding (since 2026-11-07) |
| verblib (in miniaudio's archive) | 0.5 (2022-10-25) | the same archive, `extras/nodes/ma_reverb_node/verblib.h` | MIT-0 or public domain (Unlicense), the reader's choice | `quench_audio` (the mixer) | the reverb of reverb buses, Freeverb (since 2026-11-07) |

How it is built (`quench_miniaudio`, a static library from `src/audio/Miniaudio.c`, which includes `miniaudio.h`
with `MINIAUDIO_IMPLEMENTATION` between the declarations of `extras/stb_vorbis.c` and its definitions, in the order of
miniaudio's own `tools/audioconverter`; no new archive): the engine, node graph, resource manager,
waveform generation and encoders are compiled out (`MA_NO_ENGINE`, `MA_NO_NODE_GRAPH`, `MA_NO_RESOURCE_MANAGER`,
`MA_NO_GENERATION`, `MA_NO_ENCODING`; the engine writes WAV itself, `quench::audio::encodeWav`). Headless and web
builds add `MA_NO_DEVICE_IO` (the web build also `MA_NO_THREADING`). On Apple platforms only the Core Audio and null
backends are compiled, with the frameworks linked at build time (`MA_NO_RUNTIME_LINKING`, miniaudio's advice for
App Store builds); on iOS that unit is compiled as Objective-C (miniaudio's backend uses `AVAudioSession`).

Checked in the 0.11.25 source and in the tests: the decoders read WAV (16-bit PCM and 32-bit float), FLAC, MP3 and
Ogg Vorbis from memory (`audio.decode_wav_flac_mp3`, `audio.decode_vorbis`); streams read through a miniaudio VFS over
`quench::fs` readers (`audio.stream_*`, with WAV and Ogg Vorbis files). The MP3 decoder (dr_mp3) does not
remove the encoder delay and padding of the test file (12672 frames decoded for 11025 encoded at 22050 Hz), so
gapless loops should be WAV, FLAC or Vorbis. Vorbis from memory uses stb_vorbis' pull mode
(`stb_vorbis_open_memory`), which knows the length and trims the last frame to the final granule position (the test
loop decodes to its 48000 frames); from a reader miniaudio uses the push mode, where
`ma_decoder_get_length_in_pcm_frames` is always 0 (`miniaudio.h`, its documentation of that function and
`ma_stbvorbis_get_length_in_pcm_frames`) and a seek back reopens the decoder. The engine's streams need neither: they
read until the decoder gives no frames and then seek to the start, and the push mode gives the same frames as the
pull mode (`audio.stream_vorbis_loop`, bit for bit). The decoder opens a file that starts with `OggS` as
Vorbis directly, since miniaudio's trial order puts MP3 before Vorbis. stb_vorbis allocates with `malloc` and
`alloca` while it decodes; that runs on jobs, never on the audio thread. The null backend runs a device thread that discards the mix
(`audio_device.null_device`).

verblib's implementation is compiled into the same unit (`VERBLIB_IMPLEMENTATION`); miniaudio's own `ma_reverb_node`
around it is not (no node graph). Checked in its source: Freeverb's eight combs and four allpasses per channel with
their buffers inside the `verblib` struct (407960 bytes with the default `VERBLIB_MAXIMUM_SAMPLE_RATE` of 4 x 44100;
the engine allocates one per reverb bus when the mixer is created), so `verblib_process` and the parameter setters
allocate nothing (`audio.mixer_render_allocates_nothing` counts it); `verblib_initialize` fails outside 22050 to
176400 Hz and only fills the struct and clears the buffers (the mixer calls it again to clear an idle reverb). Its
tail does not decay to exact zeros: with only exact zeros counted as silence, an impulse's tail still had non-zero
samples after 10 s at room sizes 0.2, 0.5 and 0.8. The likely cause is its `undenormalise`, which adds and subtracts
1 and so rounds the filters to steps of about 2^-23, enough to keep a small cycle going with feedback above 0.5 (not
traced further). The mixer therefore treats a reverb under -100 dB as silent ([Audio](audio.md#reverb)).

HRTF ([Audio](audio.md#hrtf), since 2026-11-07). No library and no FFT: measured head-related impulse responses,
reduced by `tools/make_hrtf_table.py` into `src/audio/HrtfTable.inc` (checked into the repository) and listed with
their licence in `THIRD_PARTY_LICENSES` (shipped).

| Source | Commit | Licence | In | Purpose |
|---|---|---|---|---|
| SADIE HRTF database, Subject 002 (a Neumann KU100 dummy head, measured by the University of York's SADIE project), as Resonance Audio distributes it in `third_party/SADIE_hrtf_database` (`WAV/Subject_002/DFC/48K_24bit`: 1555 directions, diffuse-field compensated, 256 taps, 24-bit stereo WAV at 48 kHz) | `4556a46afd4ffae092aa281bfd072eb0279d3a29`; archive SHA256 `f7f3fbb53dbcd4f14812a7e4c2825c37423f45487a4710a34ff3f922a5efec77` (32,866,260 bytes) | Apache-2.0 (the folder's `LICENSE`, without a copyright line; the repository has no NOTICE file); York's own page was not checked | `quench_audio`: `src/audio/HrtfTable.inc` (386 directions x 2 ears x 128 taps of 16 bits, 198 KB in the binary; 479 KB of source) | binaural rendering of spatial sounds |

A table in the repository rather than a pinned archive, as with the LTC tables (stage 12): the archive is the whole of
Resonance Audio, 33 MB, and every configure (headless and web builds included) would download it for 0.2 MB of data.
The script reads the archive with Python's standard library, checks its SHA256 and writes the same file on every run;
the file's header states what was changed (the Apache-2.0 condition for modified files). The filters are convolved
directly (128 multiply-adds per ear and sample at 48 kHz, about 1.2 us per millisecond of audio and voice on the M4
Pro, [Audio](audio.md#hrtf)); an FFT library would be a new dependency for a speed the default of 8 HRTF voices does
not need. Neither game uses it, so no game pin is affected.

**Games.** TrailForge builds its own `miniaudio_lib` from the same commit with another configuration (encoder on,
FLAC off, every backend). When it moves to an engine with `quench_audio` (0.5.0), both libraries end up in its link
(`quench_app` links `quench_audio` and `quench_audio_device`). Checked with a link experiment on the Mac (two static
archives of `miniaudio.c` with the two configurations, outside both repositories): the linker loads one of the two
objects for every `ma_*` symbol, without an error or a warning, so engine code compiled against one configuration
may call the other (no FLAC; different device and context structures). TrailForge therefore has to drop
`miniaudio_lib` and use the engine's audio (or link `quench_miniaudio`) when it moves to 0.5.0; its WAV capture uses
`ma_encoder_*`, which the engine's build does not have (`quench::audio::encodeWav` or `--audio-capture` replace it).
Ashfall does not use miniaudio.

## Added in stage 8

Animation ([Animation](animation.md)). One library, in `cmake/Dependencies.cmake`, listed with its licence in
`THIRD_PARTY_LICENSES`; every configure downloads it (headless and web builds included).

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| ozz-animation | 0.17.0 | `744eb9d99f606eda849acb0b1204f7a3dc20bca1`, SHA256 `a29a8a014b571487d9a6dabebeed57627fc19bf1f0ebf531b0c76384840c3b74` | MIT | `quench_animation` (`quench_ozz`: the runtime; `quench_ozz_offline`: the builders, for the build functions only), `quench_cook` | sampling, blending, IK, local-to-model matrices; skeleton and clip building, key reduction, additive clips |

How it is built: ozz's own CMake needs 3.30 (the engine's minimum is 3.28), so the engine fetches the archive
without it (`SOURCE_SUBDIR no-cmake`) and compiles the runtime (`base` and `animation/runtime`) and the offline
library (`animation/offline`, without its glTF and FBX importers and tools) as two static libraries, without
warnings (`-w`, third-party code). Its headers are private to `quench_animation` (no ozz type in a public header).
Neither game uses ozz, so no game pin is affected.

Checked in the 0.17.0 source and in the tests: `SamplingJob` with a per-clip context, `BlendingJob` with per-joint
weights and additive layers, `LocalToModelJob`, `IKTwoBoneJob`, `IKAimJob`, `SkeletonBuilder`, `AnimationBuilder`,
`AnimationOptimizer`, `AdditiveAnimationBuilder` and `MotionExtractor` (root motion into position and rotation
tracks when a clip set is built) are what the engine calls. Its SIMD math is SSE and AVX only, so on ARM (the Mac,
the iPhone) and WebAssembly it runs its scalar reference implementation (the cost is in
[Performance](performance.md#measurements)). Its runtime interpolates rotations normalized-linearly, glTF
spherically: the cook adds keys where it matters ([Animation](animation.md#cooking)). Its archives check their tags
only with asserts, so the engine wraps them in a container with a checksum. Events, state machines, root motion
accumulation, foot placement and GPU skinning are the engine's own; ozz's `track_triggering_job` is not used (events
are markers stored with each clip).

## Added in stage 9

DXC for the shader entries with ray queries ([Architecture](architecture.md#shaders)): a build-time host tool, not
linked into or shipped with anything. glslang cannot parse `RayQuery` or `RaytracingAccelerationStructure`, and DXC
publishes release binaries for Windows and Linux x86-64 only, so on macOS (and other non-Windows hosts) the engine
builds the release tag from its source archives (`cmake/QuenchDxc.cmake`, `cmake/BuildDxc.cmake`), not from an SDK
installed on the system (the LunarG Vulkan SDK ships a dxc; it is not used). On Windows hosts the release archive
that `cmake/ShaderToolchain.cmake` already pins for DXIL is used.

| Archive | Commit | SHA256 | Licence |
|---|---|---|---|
| DirectXShaderCompiler v1.9.2609 | `01b62ad47db7dee3dd33f90e7339cf9e860b3f93` | `c48c223df13ba425fd9beda9843754defbcd379a3811a6a0e590110be57168c7` | University of Illinois/NCSA (`LICENSE.TXT`; `ThirdPartyNotices.txt` lists parts under other permissive licences) |
| SPIRV-Headers (its submodule at that tag) | `496543121ce6419f23d6fa5d7194ba66c36212d2` | `a9bb9c48713245eacf97cc539b6f1d45405a92d8813f8b82e635f0a085ee9898` | MIT |
| SPIRV-Tools (its submodule at that tag) | `ef96ed763b43b59b33b31b362f09a02b729fa1c9` | `82c62146083fd558735a3171cf97cfc47903ca7d368482e87f94bd44883c0f00` | Apache-2.0 |
| DirectX-Headers (its submodule at that tag) | `980971e835876dc0cde415e8f9bc646e64667bf7` | `b5a4b6d8806ff7f29f19879f83d015dbe8740676d4ca0b48647a789cc7773c4e` | MIT |

The first configure on a machine that needs it (a build with shaders: not `headless`, not the web build) downloads
the four archives, builds `dxc` and `libdxcompiler` with DXC's own CMake cache (`cmake/caches/PredefinedParams.cmake`,
Release, no tests) and Ninja, and keeps only them with the two licence files in a per-machine tool cache
(`QUENCH_TOOL_CACHE`; default `~/Library/Caches/Quench/dxc-1.9.2609-01b62ad` on macOS); every build tree and game on
the machine shares it, and a file lock lets concurrent configures wait for one build. Measured on the M4 Pro
(2026-11-06): 135 s of wall time (1146 s user, 95 s system), about 365 MB of scratch space at its peak (sources and
build tree, deleted afterwards), 27 MB kept (`dxc` 0.6 MB, `libdxcompiler.dylib` 27.8 MB). `QUENCH_RAY_QUERY_DXC`
names another dxc; with `QUENCH_RAY_QUERY_SHADERS=OFF`, or when the build fails (a warning), the ray query entries
are left out and the renderer falls back as on a device without ray tracing. The iOS presets use the macOS DXC
through `host-tools`' `quench_shaderc` like every other shader step. Neither game uses it, so no game pin is
affected.

glslang stays for every other entry (decided without the user, 2026-11-06): its SPIR-V of the existing shaders is
what every golden image was made with; DXC's HLSL rules differ in places that would mean checking every shader and
capture again; and glslang is a library inside `quench_shaderc` where DXC is a separate executable built from source.

## Added in stage 11

Vertex tangents ([Assets](assets.md#cooked-formats), [Render](render.md)); the user chose MikkTSpace tangents stored
in the vertices on 2026-11-06. One library, in `cmake/Dependencies.cmake`, listed with its licence in
`THIRD_PARTY_LICENSES`; every configure downloads it (headless and web builds included).

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| MikkTSpace | none (commit, 2020-03-26) | `3e895b49d05ea07e4c2133156cfa94369e19e409`, SHA256 `aeba65ddee85a679133d510d71d00b108f603752f90b15b9ecf7777033f6e351` | zlib (the notice in both files, `mikktspace.c` and `mikktspace.h`; the README has none) | `quench_assets` (`quench_mikktspace`, a static library from `mikktspace.c`), `quench_cook` through it | tangents where a glTF has none (`quench_cook`) and for procedural meshes (`render::computeTangents`), the frame normal map bakers use |

The archive has no CMake project; the engine compiles its one C file without warnings flags (third-party code) and
calls it only from `src/assets/Tangents.cpp` (`assets::generateTangents`), so no MikkTSpace type is in a public
header. Its repository has had no commit since 2020; it is the reference implementation Blender, the glTF sample
models and most bakers use. Neither game uses it, so no game pin is affected. One patch
(`cmake/patches/MikkTSpaceRotate.cmake`, FetchContent's `PATCH_COMMAND`): its two quicksorts rotate a random seed
with a right shift by 32 when the rotation is 0, undefined behaviour that UndefinedBehaviorSanitizer stops in the
`asan` preset; the shift is masked (`>>((32-t)&31)`), the result the hardware gave, and the changed lines are marked
in the source as the zlib licence asks. The demo's cooked models were byte-identical before and after.

## Added in stage 12

Area lights ([Render](render.md#area-lights)). No library: fitted tables and shader code from the LTC paper's
reference code, checked into the repository, listed with their licence in `THIRD_PARTY_LICENSES` (shipped).

| Source | Commit | Licence | In | Purpose |
|---|---|---|---|---|
| selfshadow/ltc_code (`fit/results/ltc.js`; `webgl/shaders/ltc/ltc_quad.fs`, `ltc_disk.fs`, `ltc_line.fs`) | `31e5e96b54f98f33098f8503003119ba2231a1c6`; `ltc.js` SHA256 `21071160163defd419b8f754ab604a8e60c44fcf539bfff9916e0e8e82316c1d` | BSD-2-Clause, with a clause asking for a reference to the paper (Heitz, Dupuy, Hill, Neubelt, "Real-Time Polygonal-Light Shading with Linearly Transformed Cosines", SIGGRAPH 2016) in code that uses or adapts it; the licence was read in the repository's `LICENSE` at that commit | `quench_render`: `src/render/LtcTable.inc` (the 64 x 64 GGX fit, written by `tools/make_ltc_table.py`, which checks the SHA256), `shaders/quench/AreaLights.hlsli` (the quad, disk and line integrals, ported to HLSL) | raster shading of rect, disk and tube lights: diffuse and specular |

The paper's reference is in the header comments of both files, in `THIRD_PARTY_LICENSES` and in
[Render](render.md#area-lights). The tables are 32-bit floats (two RGBA32F layers, 128 KB): at low roughness and
grazing angles their elements go down to 1e-10, below half precision. Neither game uses them, so no game pin is
affected.

## Added for stage 9 and 11's remaining work

Screen-space ambient occlusion ([Render](render.md#screen-space-ambient-occlusion)), 2026-11-07. No library: shader
code adapted from XeGTAO, checked into the repository with its notice, listed with its licence in
`THIRD_PARTY_LICENSES` (shipped).

| Source | Commit | Licence | In | Purpose |
|---|---|---|---|---|
| GameTechDev/XeGTAO (`Source/Rendering/Shaders/XeGTAO.hlsli`: `XeGTAO_MainPass`, `XeGTAO_FastACos`) | `a5b1686c7ea37788eeb3576b5be47f7c03db532c`; `XeGTAO.hlsli` SHA256 `30faf4f5013916c14694db20fe9ec7f0c786f2edac7610968f9391987115064e` | MIT (Copyright (C) 2016-2021, Intel Corporation; the repository's `LICENSE` and the file's SPDX line, read at that commit) | `quench_render`: `src/render/shaders/screenspace.hlsl` (`ss_gtao_fs`; the changes are listed in its header) | GTAO's horizon search, the fallback of the traced occlusion |

The half-resolution layout (the top-left pixel of every 2 x 2 block) follows Ashfall's screen-space effects
(`shaders/scene.hlsl` at Ashfall `2d5db57`, the same author); no Ashfall code was copied for GTAO. Neither game uses
it, so no game pin is affected.

Screen-space reflections ([Render](render.md#screen-space-reflections)), 2026-11-07. No library and no third-party
code: the march, its bisection and the hit's confidence are moved from Ashfall's `ssr_fs` (the same file and
commit, the same author, released under the engine's licence as it lands here) and generalized; the GGX sampling
is the engine's own (`RayCommon.hlsli`). Nothing to add to `THIRD_PARTY_LICENSES`.

## Added for stage 6's remaining work

ASTC 4x4 textures for iOS ([Assets](assets.md#cooked-formats)), 2026-11-07. One library, in
`cmake/CookToolchain.cmake` with the cooker's others, listed in `THIRD_PARTY_LICENSES` with the build-time tools
(it is not linked into any program: devices sample ASTC themselves).

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| astc-encoder | 5.7.1 | `0affb51aaf0e0de3a8b038fa32487d59754a1eed`, SHA256 `2dab18a2d89609d45b83b0395b5b0865358edcf65dba440ff7ebb2c74909a682` | Apache-2.0 (`LICENSE.txt`; every compiled file carries the SPDX line; no NOTICE file) | `quench_cook` only | ASTC 4x4 encoding (the medium preset, LDR sRGB or linear); decoding in the cook's tests |

How it is built: its CMake builds one library per instruction set and its command line tool, so the engine fetches
the archive without it (`SOURCE_SUBDIR no-cmake`) and compiles its 22 library sources into `quench_cook_lib`, without
warnings (`-w`, third-party code) and with `-ffp-contract=off` (upstream's default "invariance" setting: the same
output for any build type). The instruction set comes from the compiler's own macros (NEON on arm64, SSE2 or better
on x86-64). Its `ThirdParty/` (image readers for its command line tool) is not compiled. The archive is 35 MB (test
images); the cook downloads it with its other libraries at every host configure. Neither game uses it.

Checked in the 5.7.1 source and in the tests: `astcenc_compress_image` takes a strip of block rows, so the cook
compresses rows in parallel on the job system with one context per worker (`astcenc_compress_reset` between
images); the output is the same without workers and with 3 (`cook.cook_output_independent_of_threads`). A context
allocated with a parent context (`astcenc_context_alloc`'s `parent` argument) converts the parent's already
converted quality limit again, so the cook allocates each one from the configuration instead. Every
`astcenc_context_alloc` also writes the encoder's global angular tables (`prepare_angular_tables`), which contexts
read while they compress: ThreadSanitizer reports the race (the values written are the same each time). The cook
allocates contexts under an exclusive lock and compresses under a shared one.

Basis Universal textures ([Assets](assets.md#basis-universal)), 2026-11-07. One library: its transcoder in the
runtime, its encoder in the cook. Listed in `THIRD_PARTY_LICENSES` with its NOTICE file and the Zstandard licence
(the transcoder is shipped), and with the build-time tools (the encoder).

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| Basis Universal (BinomialLLC/basis_universal) | 2.50 | `9bebe16726b3a61c8c213eeee3b7cffb462ef34e`, SHA256 `8f4397a8d547ab07736c34a8d835e783cd019c3a0bd83d343c1bc4ebe7c570df` | Apache-2.0 with a NOTICE file (`LICENSE`, `NOTICE`); its `zstd/` (Zstandard 1.5) BSD-3-Clause; in the encoder also tinyexr (BSD-3-Clause), qoi and tinydds (MIT), jpgd and pvpngreader (public domain or Apache-2.0) | `quench_assets` (`quench_basisu_transcoder`: the transcoder and its Zstandard decoder); `quench_cook` (`quench_basisu_encoder`) | ETC1S and UASTC LDR 4x4 KTX2 files: encoding in the cook, transcoding at load time to BC7, ASTC 4x4, ETC2 or RGBA8 |

How it is built (`cmake/QuenchBasisu.cmake`): the release archive is 197 MB (test images, web demos) for 13 MB of
sources, so it is not fetched into every build tree. The first configure of a machine downloads it once, checks its
SHA256, keeps `transcoder/`, `encoder/`, `zstd/` and the licence files in the per-machine tool cache
(`~/Library/Caches/Quench/basisu-2.50-9bebe16`, 12 MB; `cmake/QuenchToolCache.cmake`, shared with DXC's build) and
deletes the archive; `QUENCH_BASISU_DIR` names a source tree of the same commit instead. The transcoder is one
translation unit (`src/assets/BasisTranscoder.cpp` includes `basisu_transcoder.cpp` unchanged) with
`BASISD_SUPPORT_KTX2=1`, `BASISD_SUPPORT_KTX2_ZSTD=1` and the targets the engine never asks for off (`PVRTC1`,
`PVRTC2`, `ATC`, `DXT1`, `DXT5A`, `FXT1`, `ETC2_EAC_RG11` = 0), built with `-w -fno-strict-aliasing` as upstream
does: `libquench_basisu_transcoder.a` is 1,285,384 bytes, and it adds 0.96 MB to a stripped arm64 program (1.32 MB
with every target; measured with a program that transcodes to the five targets). Its Zstandard decoder
(`zstddeclib.c`, through `src/assets/BasisZstd.c`) gets prefixed symbol names (`src/assets/BasisZstdNames.h`,
`#pragma redefine_extname`), so the cook can link the full Zstandard beside it and a game its own. The encoder
(`cmake/CookToolchain.cmake`) compiles upstream's library sources without OpenCL, SSE and its astcenc fork
(`BASISU_SUPPORT_OPENCL=0`, `BASISU_SUPPORT_SSE=0`, `BASISU_SUPPORT_ASTCENC=0`), against the engine's transcoder
and with `zstd/zstd.c`: `libquench_basisu_encoder.a` is 4,150,424 bytes, built only with the cook. Its job pool has
one thread (the caller's): the build cooks files in parallel. The web build (`wasm-node`) compiles the transcoder as
WebAssembly and runs its tests under Node.js. Neither game uses it.

Checked in the v2.50 source and in the tests: `ktx2_transcoder_state` has no constructor, and its cached level index
starts as whatever the memory held: `transcode_image_level` then skipped the Zstandard decompression of a UASTC
level in some processes (its output was garbage). The engine calls `clear()` on every state it makes. The transcoder
needs `basisu_transcoder_init()` once per process (17 to 34 ms on the M4 Pro, its tables), which the engine calls
under a `std::call_once` on the first loading job that transcodes. ETC1S is a subset of ETC1, so its ETC2 RGB8 output
is exact; UASTC LDR 4x4 is a subset of ASTC 4x4, so its ASTC output is exact.

Asset hot reload on a device and shader hot reload (2026-11-07) add no library. Shader hot reload uses SDL's
process API (pinned SDL 3.4.18). Checked in its source (`src/process/posix/SDL_posixprocess.c`): `posix_spawnp`, so
a bare program name is looked up in `PATH`, and the app's ends of the pipes are non-blocking, so the frame reads a
compiler's output and asks `SDL_WaitProcess(..., false, ...)` without waiting. On iOS SDL has no processes; the
engine does not try them there.

## Added for navigation

Navigation ([Navigation](navigation.md)), 2026-11-07. One library, in `cmake/Dependencies.cmake` (also in the
`headless` and `wasm-node` builds), listed with its licence in `THIRD_PARTY_LICENSES` (shipped).

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| Recast & Detour (recastnavigation) | 1.6.0 | `6dc1667f580357e8a2154c28b7867bea7e8ad3a7`, SHA256 `f565cc91b85df95a656cfc672e41c02e8aa44ba2363905aa8277ce20ea87491d` | zlib (`License.txt`) | `quench_navigation` (`quench_recast`) | voxelizing level geometry into tile layers (Recast), navmesh tiles from layers with obstacles marked in (DetourTileCache's builder), the navmesh and its queries (Detour), crowds (DetourCrowd) |

How it is built: its CMake (minimum 3.1) builds the demo, the tests and DebugUtils by default, so the engine fetches
the archive without it (`SOURCE_SUBDIR no-cmake`) and compiles the 26 sources of Recast, Detour, DetourCrowd and
DetourTileCache into `quench_recast`, without warnings (`-w`, third-party code) and with `DT_POLYREF64=1` (64-bit
polygon references: 16 bits of salt, 28 of tile, 20 of polygon, so large tiled worlds fit; Detour's 32-bit default
leaves at least 10 bits of salt and splits the rest). `libquench_recast.a` is 385,024 bytes in the `release` preset.
DebugUtils and the demo are not compiled: the engine draws its own debug geometry. Neither game uses it.

Checked in the 1.6.0 source and in the tests:

- `dtTileCache` keeps its tiles, obstacles and rebuild queue itself and rebuilds tiles on the calling thread, one
  call at a time. The engine uses only its builder functions (`dtBuildTileCacheLayer`, `dtDecompressTileCacheLayer`,
  `dtMarkCylinderArea`, `dtMarkBoxArea` with a rotation, `dtBuildTileCacheRegions`, `...Contours`, `...PolyMesh`)
  and keeps the layers and obstacles in `NavMesh`, so tiles build in parallel on the job system.
- `dtDecompressTileCacheLayer` hands the compressor a buffer for four grids (heights, areas, connections and the
  regions it fills itself); the engine stores layers uncompressed and its compressor accepts three quarters of that.
- Obstacles are not grown by the agent's radius in DetourTileCache (the sample grows nothing either; its walls come
  from erosion); the engine grows them by the radius and the climb height before marking them.
- `dtNavMesh::addTile` writes links to the neighbouring tiles into the tile's data, so the same tile's bytes differ
  with the order tiles were added; the engine hashes a tile's data before adding it (`NavMesh::contentHash()`).
- `dtCreateNavMeshData` keeps an off-mesh link only in the tile its start lies in, and only when the start is
  within the climb height of that tile's polygons.
- `dtCrowd` crosses off-mesh links itself, along a straight line at half the agent's speed, in its private
  `m_agentAnims`: a game cannot drive the crossing (a jump arc, a ladder clip) through it. The engine reports the
  link's start and end and its progress; a game-driven crossing is remaining work.
- `dtCrowd::checkPathValidity` asks for a new path when a tile under the corridor was replaced and leaves
  `targetReplan` set after it, so arrival is checked on the target state and the corridor's end only.
- `DT_CROWD_OPTIMIZE_VIS` (`dtPathCorridor::optimizePathVisibility`) shortcuts an agent's corridor along a raycast,
  which takes any polygon the filter lets through whatever its area costs: agents walked straight across the demo's
  mud at cost 5 (`navigation.crowd_keeps_area_costs` failed with it: 86 steps in the mud). The engine sets it only
  for agents whose filter gives every area the same cost; `DT_CROWD_OPTIMIZE_TOPO` (a short path search with the
  costs) stays on for all.
- Tile references: `dtNavMesh::addTile` without a reference takes the next free tile slot, so references depended on
  the order tiles finished in. The engine gives each layer of a tile column a fixed slot with the slot's next salt,
  so the same build gives the same references and a rebuilt tile new ones.
- Tiles made by DetourTileCache's builder have no detail meshes (`dtCreateNavMeshData` gets none), so a polygon's
  height is that of its vertices: the demo's stairs are one sloped polygon under the steps, within the climb height
  of each step; the debug geometry draws the polygons and the demo lifts it toward the camera.
- With `DT_POLYREF64` a `dtLink` holds a 64-bit reference, but Detour aligns a tile's sections to 4 bytes
  (`dtAlign4`), so the links can sit 4 bytes off an 8-byte boundary: UndefinedBehaviorSanitizer stopped 14
  `navigation.*` cases, `cook.cook_navmesh` and the demo's smoke runs in the `asan` preset (upstream issue #669; the
  open pull request #791 aligns to 8 bytes). The engine patches `dtAlign4` to round up to 8 bytes when
  `DT_POLYREF64` is defined (`cmake/patches/DetourAlign8.cmake`, marked in the source as the zlib licence asks):
  every writer and reader of tile and layer data uses it. The layer header is 56 bytes either way, so cooked
  layers keep their size.

## Added for profiling

Tracy ([Performance](performance.md#profiling-with-tracy)), 2026-11-07, in `cmake/QuenchTracy.cmake`. Fetched only
with `QUENCH_TRACY` (off by default; the `profile` preset): other builds download, compile and link none of it.
Listed in `THIRD_PARTY_LICENSES`: Tracy with the libraries shipped (in profile builds only), its tools' libraries
with the build-time tools.

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| Tracy (wolfpld/tracy) | 0.15.0 (2026-11-05) | `f2a4f2529e7e71844c9e434b877770a21ecf7587`, SHA256 `12e847c3a50e4dba3f7d05d3b0abce4c8d635fec979b6ba9395ce8e863d96dec` | BSD-3-Clause (`LICENSE`); in the client's sources: rpmalloc (public domain), libbacktrace (BSD-3-Clause), LZ4 (BSD-2-Clause), moodycamel's ConcurrentQueue (BSD-2-Clause), SPSCQueue (MIT) | `quench_core` (`quench_tracy`: the client) with `QUENCH_TRACY`; `tracy-capture` and `tracy-csvexport` (the server library) | zones, GPU zones, plots, messages; recording and exporting captures without the GUI |
| capstone | 6.0.0-Alpha11 | `b2bf6327b5c7dc43829130b7ccdb02ef9a65a990`, SHA256 `f0f4c867df07b2d15fb5165e891a79bfa92b8098434b43a837d70f12b7b88cd9` | BSD-3-Clause (`LICENSE.TXT`; its LLVM-derived parts under the University of Illinois/NCSA licence, `LICENSES/`) | `tracy-capture`, `tracy-csvexport` only | Tracy's server disassembles sampled code with it (the tools link it; captures here have no samples) |
| Zstandard | 1.5.7 | `f8745da6ff1ad1e7bab384bd1f9d742439278e99`, SHA256 `4b0bd1f0cfb25e61b9103c35f27395530ff5b4c0d2513a00fd745849e85ea52c` | BSD-3-Clause (`LICENSE`; dual with GPLv2, BSD chosen) | `tracy-capture`, `tracy-csvexport` only | the compression of `.tracy` files |
| PPQSort | 1.0.6 | `21c5a20ca3daf572caaf0a8522db32e27e28fa1d`, SHA256 `b9b3a1b226bc19fffac2d080d1775b5350573856a61893e444f5ffa7cc982242` | MIT (`LICENSE`) | `tracy-capture`, `tracy-csvexport` only (header-only) | the server's parallel sort |

How it is built: Tracy's own CMake builds the client as a library with options of its own and its tools with
CPM, which fetches their dependencies by tag without a hash. The engine fetches Tracy's archive without it
(`SOURCE_SUBDIR no-cmake`) and builds `public/TracyClient.cpp` (one translation unit, as upstream recommends) into
`quench_tracy` with `TRACY_ENABLE` and `TRACY_ON_DEMAND`, plus `TRACY_ONLY_LOCALHOST` on desktops and
`TRACY_NO_BROADCAST` on iOS and Android, without warnings (`-w`, third-party code). The tools (`QUENCH_TRACY_TOOLS`,
on in host builds with `QUENCH_TRACY`, off when cross-compiling) are Tracy's server sources as its
`cmake/server.cmake` lists them, with statistics, and `capture/` and `csvexport/`, against the versions its
`cmake/vendor.cmake` names, pinned above by commit and hash. PPQSort gets the two changes Tracy's CPM call makes
(`cmake/patches/TracyPpqsort.cmake`: no `<bitset>` include in debug builds, a counting semaphore instead of a binary
one); capstone gets the architectures Tracy's build keeps (ARM, AArch64, x86, without AT&T syntax). The first
configure of the `profile` preset downloads the four archives (33 MB, Tracy's 21 MB of it). `libquench_tracy.a`
is 381,472 bytes; the demo's stripped program grows by 314,480 bytes with `QUENCH_TRACY` and by 208 bytes without
it (the job names). Neither game uses it.

Checked in the 0.15.0 source:

- **Metal**: `public/tracy/TracyMetal.hmm` times command encoders (a zone around the creation of an encoder, its
  name fixed at compile time, two timestamp buffers of 4096 queries it allocates itself, ARC required). The engine
  does not use it: its native backend already samples every encoder for its own pass timing (one sample buffer per
  command buffer), and a range there spans several encoders. It sends those timestamps to Tracy through the C API's
  GPU calls instead (`___tracy_emit_gpu_new_context_serial` with `GpuContextType::Metal`, zones with names
  allocated at run time, `___tracy_emit_gpu_time_serial`), in `src/core/Profile.cpp`.
- **Vulkan**: `TracyVulkan.hpp` (timestamp queries; calibrated with `VK_EXT_calibrated_timestamps` where present);
  also Direct3D 11 and 12, OpenGL, OpenCL, CUDA and WebGPU (`TracyWebGPU.hpp`). Not used: SDL GPU does not expose
  its command buffers' native handles.
- **On demand**: `TRACY_ON_DEMAND`. Unconnected, a zone checks one flag; the program announces itself by UDP
  broadcast every 3 s unless `TRACY_NO_BROADCAST`. `TRACY_PORT` (the environment variable) fixes the port. Frames
  before the connection are counted but not recorded; on every connection the client sends again what it deferred
  (GPU contexts and their names among it).
- **Fibers**: `TRACY_FIBERS` with `TracyFiberEnter` and `TracyFiberLeave` (opt-in, it costs every zone). Not
  enabled: the job system runs jobs on threads, not fibers.
- **Emscripten**: not a documented target; the client has a few `__EMSCRIPTEN__` checks (thread names, no
  rpmalloc), and it needs threads and TCP sockets, which a browser does not give it. `QUENCH_TRACY` is forced off in
  WebAssembly builds. (Tracy's GUI has a web build, a viewer of saved captures.)
- On macOS `tracy-capture` started before the program listens fails at once ("disconnected during the initial
  connection handshake", exit code 3); `tools/tracy_capture.py` starts it again until it connects. Tracy's GUI of
  0.14.1 refuses 0.15.0 captures (`UnsupportedVersion` for a newer file).

## Added for the web build

The browser build ([Platforms](platforms.md#web-webassembly)), 2026-11-10, experimental. Only the `web` preset
fetches or builds any of this.

| Library or tool | Version | Pin | Licence | Used for |
|---|---|---|---|---|
| Tint (Dawn's shader compiler) | Dawn's commit of 2026-11 | `66f899221d41dbc6d6257350c4b654a9b375c7f2`, SHA256 `9aedcfdbc0c4b05379c675018bc7c42bec8bee4b94b5a5d660e31695d86a79b2` | BSD-3-Clause | host tool: the shaders' SPIR-V to WGSL |
| abseil-cpp (for Tint) | the commit Dawn's DEPS names | `cf015c9b764fae69f2140ff2504cb9a4e3de06fc`, SHA256 `689091fabffee3f42828d8eb060ca8c9a303cc52626e6833ec89c4bd4a8f2913` | Apache-2.0 | Tint's build |
| SPIRV-Headers (for Tint) | the commit Dawn's DEPS names | `6efe5ae6b7c6ad29da3f2cc3f164b9c3d72b78b1`, SHA256 `d035de73b4085301bf921dc66997ce993fbf7c0d78f3308e67b6be2513a8b88c` | MIT | Tint's SPIR-V reader |
| SPIRV-Tools (for Tint) | the commit Dawn's DEPS names | `b570f00a782a7bf4006964e8284dd8c10c4c549b`, SHA256 `5f03c36bcf930fdc766821eb76f18fe81ab1492f69e4995d7b6f2b87132c8ffb` | Apache-2.0 | Tint's SPIR-V reader |
| emdawnwebgpu (Emscripten's port) | v20260423.175430, Dawn revision `31e25af254ab572c77054edec4946d2244e184dd` | pinned by Emscripten 6.0.13 (`--use-port=emdawnwebgpu`, downloaded by `emcc` with its own hash check), not by the engine | MIT or NCSA (`webgpu.cpp`, `library_webgpu.js`); BSD-3-Clause (`webgpu.h`) | `<webgpu/webgpu.h>` over the browser's WebGPU; linked into web programs |
| miniaudio's Web Audio backend | 0.11.25, the archive already pinned | the same | public domain or MIT-0 | sound output in a browser (`MA_ENABLE_WEBAUDIO`) |
| Google Chrome | 157.0.8103.40 (installed on the Mac, not pinned) | none | proprietary; not linked, not shipped | `tools/web_check.mjs`: the scripted checks, headless |
| Node.js | 22 or newer for `tools/web_check.mjs` (its global `WebSocket`); run with 24.21.0 | none | MIT | serves the build and drives Chrome through the DevTools protocol |

**Tint.** The browser's WebGPU takes WGSL only. `cmake/QuenchTint.cmake` and `cmake/BuildTint.cmake` build the
`tint` command line tool from the four archives above into the tool cache (`~/Library/Caches/Quench/tint-66f8992`,
8.4 MB kept; about a minute on the M4 Pro), at the first configure of a web build on a machine, with only the
SPIR-V reader and the WGSL writer (no Dawn backends, no other readers or writers); `QUENCH_TINT` names another
`tint`. Dawn's release binaries were tried first: their `tint` has no SPIR-V reader. Why Tint and not naga: Tint
is what Chrome's own WebGPU compiles WGSL with, and it builds with CMake alone (naga needs a Rust toolchain). The
engine's SPIRV-Cross pin has no WGSL output. Not shipped; listed under the build-time tools in
`THIRD_PARTY_LICENSES`.

**emdawnwebgpu** is the only WebGPU binding Emscripten 6.0.13 offers (its older built-in one, `-sUSE_WEBGPU`, was
removed in favour of this port: `library_webgpu.js` refuses `USE_WEBGPU`). The port's version follows the installed
Emscripten, which is not pinned (Homebrew): another Emscripten can bring another `webgpu.h`. Linked into web
programs, so listed in `THIRD_PARTY_LICENSES` among the shipped libraries.

**SDL** stays at 3.4.18 on the web: window (the canvas), input, main callbacks, no SDL GPU driver there. The fork of
SDL's pull request #16020 was pinned for a trial and removed again.

**Games.** Neither game builds for the web; nothing changes for them.

## Added for the ECS module

The ECS module ([ECS](ecs.md)), 2026-11-14. One library, in `cmake/Dependencies.cmake` (also in the `headless` and
`wasm-node` builds), listed with its licence in `THIRD_PARTY_LICENSES` (shipped).

| Library | Version | Commit | Licence | Linked into | Purpose |
|---|---|---|---|---|---|
| Flecs | 4.2.0 | `6566d4b7bdc597d0b74d5e0a4104d4ae6ac49402`, SHA256 `545e50b4118974cc8d89c57e3bcb5464b0a32afd23434403e9d6de16615503d6` | MIT (`LICENSE`) | `quench_ecs` (`quench_flecs`) | entities, components, queries, systems and observers for a game's own objects |

Built from its two distribution files (`distr/flecs.c`, `distr/flecs.h`) with `FLECS_CUSTOM_BUILD`: the C++ API,
systems, pipelines, timers, modules, cached queries, prefabs, the log and the default OS layer. Left out: the HTTP
server and the REST API (sockets and a thread of their own), the script language, reflection, JSON, units, alerts,
metrics, statistics and the app addon. `quench_ecs` takes the thread functions out of the OS layer, so Flecs starts
no thread (checked: `ecs_os_has_threading()` is false, `ecs.flecs_has_no_threads_and_logs_to_the_engine`). Read in
the source of this commit: `ecs_os_set_api` takes an OS layer only before the first world; a system's phase is
added to it as a tag and as its `DependsOn` target, which is what the fixed step's pipeline matches. Not built or
run: under Emscripten, for iOS, with MSVC.

**Games.** Neither game uses it; nothing changes for them.


## Planned

Added only when the stage that needs them starts ([Roadmap](roadmap.md)). Latest releases as of 2026-11-04.

| Library | Latest release | Licence | Planned use |
|---|---|---|---|
| (none) | | | |

Already pinned and kept: Dear ImGui (diagnostics). miniaudio was pinned with stage 7 (above); Vorbis decoding
(`stb_vorbis`, from miniaudio's archive) was added on 2026-11-07.

## Verified capabilities and caveats

- **ozz-animation** (pinned in stage 8, above): the runtime has sampling, blending with per-joint weights,
  `track_triggering_job` (events from user channel tracks), `ik_two_bone_job` and `ik_aim_job`; the samples include
  additive blending, partial blending, attachments, foot IK, two-bone IK, user channels, motion extraction and
  skinning. Its runtime needs C++17; the engine's `wasm-node` check runs it under Node.js. It has no state machine,
  no retargeting and no GPU skinning: the engine implements all three (retargeting at cook time, in
  `tools/cook/Retarget.cpp`).
- **fastgltf**: current versions require C++20 (`cxx_std_20` in its CMake); C++17 support ended with the 0.9 series.
  The engine is C++20, so this is fine. Checked in the 1.0.0 source: unless a `simdjson` or `simdutf` package is
  found, its configure downloads their single-file releases (5.1.0, 9.3.3) from GitHub with `EXPECTED_HASH SHA256`;
  `cmake/CookToolchain.cmake` disables `find_package` for both, so only the pinned files are used. Their headers
  trigger about 200 `-Wundef` warnings, so the cooker's third-party targets build without the engine warnings.
- **KTX-Software** (not used: the engine reads and writes KTX2 itself and takes Basis Universal from its own
  repository): bundles Basis Universal (with zstd inside it), astc-encoder, dfdutils and an ETC decoder in
  `external/`. Most files are Apache-2.0, but `external/etcdec/etcdec.cxx` is not open source (Ericsson licence).
- **Jolt Physics 5.6.0** (pinned commit): provides `JobSystemWithBarrier` (base for a custom job system),
  `JobSystemSingleThreaded` and `JobSystemThreadPool`. The engine job system implements `JobSystemWithBarrier` on
  enkiTS. Single-threaded, Jolt runs dependent jobs nested on the caller's stack: under Emscripten one `step()` of a
  sphere on a box overflowed the 64 KB default stack by about 12 KB. `quench_physics` therefore links WebAssembly
  programs with `-sSTACK_SIZE=1048576`, the value Jolt uses for its own WebAssembly programs.
- **enkiTS**: `ProfilerCallbacks::threadStart` runs on each worker at start; the engine calls
  `raiseWorkerThreadPriority()` there. `WaitforTask` runs other tasks while it waits, so a wait on the frame thread
  helps instead of blocking. Built from its one source file (`src/TaskScheduler.cpp`) with three task priorities.
- **SDL GPU**: no ray tracing, no GPU timestamps, no native handles (see
  [Architecture](architecture.md#graphics-layer); the MSVC build adds the first two to the driver's own sources,
  [Windows ray queries](windows-ray-queries.md)). Checked in the 3.4.18 source: device creation needs SDL's video
  subsystem for every driver; parameter checks (mipmap generation, texture format support) run only in its debug
  mode; the Vulkan backend requests `depthClamp` but not `depthBiasClamp`, so the bias clamp is zeroed there; the
  `SDL_GPU_DRIVER` hint overrides the driver name a program asks for.
- **SDL on macOS with Vulkan**: SDL looks the Vulkan loader up by bare names, which `dlopen` does not search for in
  Homebrew's `/opt/homebrew/lib`; the tests set `SDL_VULKAN_LIBRARY` to the loader `find_library` found. In its
  debug mode SDL enables `VK_LAYER_KHRONOS_validation` when the loader lists it and fails to create the device if the
  layer then does not load; Homebrew's layer manifest names its library without a path, so the tests also set
  `DYLD_FALLBACK_LIBRARY_PATH`. SDL registers no debug messenger: the layer prints its messages to stdout, and the
  `gpu_vulkan` tests fail on "Validation Error" or "Validation Warning" in the output.
- **SDL revision**: the archive has no `REVISION.txt`, and SDL's configure would take `git describe` of the enclosing
  repository as its revision (`SDL_GetRevision()`); `cmake/Dependencies.cmake` sets `SDL_REVISION` to
  `SDL-3.4.18-829a65d7`.
- **glslang** (pinned commit): its configure step warns that `ENABLE_HLSL` is deprecated and that the HLSL front end
  will be removed in a future major release (KhronosGroup/glslang#4210). The pin keeps working. Before moving the
  glslang pin, check that the HLSL front end is still there; if it is gone, the SPIR-V path needs another HLSL
  compiler on the Mac: DXC builds and runs on macOS hosts and emits the SPIR-V of the ray query entries since stage
  9 ("Added in stage 9"), so it is the candidate.
- **SPIRV-Cross**: built from an archive without `.git`, its configure step picks up the git hash of the enclosing
  repository (the engine's or a game's) as its version string. Cosmetic; it does not affect the output.
