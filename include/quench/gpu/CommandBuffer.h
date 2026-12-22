#pragma once

// Command recording. A command buffer is acquired from gpu::Device, filled with passes and submitted once, on the
// thread that acquired it. At most one pass is open at a time; a pass ends when end() is called or when it is
// destroyed. Commands run on the GPU in submission order.

#include <quench/core/Result.h>
#include <quench/gpu/Resources.h>
#include <quench/gpu/ShaderBlob.h>
#include <quench/gpu/Types.h>

#include <array>
#include <cstdint>
#include <span>

struct SDL_Window;

namespace quench::gpu {

class CommandBuffer;

struct TextureRegion {
    TextureRef texture{};
    std::uint32_t mipLevel = 0;
    std::uint32_t layer = 0; // array layer or cube face
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t z = 0;      // 3D textures
    std::uint32_t width = 0;  // 0: to the edge of the level
    std::uint32_t height = 0; // 0: to the edge of the level
    std::uint32_t depth = 1;
};

struct ColorTarget {
    TextureRef texture{};
    std::uint32_t mipLevel = 0;
    std::uint32_t layer = 0;
    LoadOp load = LoadOp::Clear;
    StoreOp store = StoreOp::Store;
    Color clear{};
    TextureRef resolveTexture{}; // StoreOp::Resolve or ResolveAndStore: the single-sample texture to resolve into
    std::uint32_t resolveMipLevel = 0;
    std::uint32_t resolveLayer = 0;
    bool cycle = false;        // write to fresh memory if the GPU may still use the texture (not with LoadOp::Load)
    bool cycleResolve = false; // the same for resolveTexture
};

struct DepthTarget {
    TextureRef texture{};
    std::uint32_t mipLevel = 0;
    std::uint32_t layer = 0;
    LoadOp load = LoadOp::Clear;
    StoreOp store = StoreOp::DontCare;
    float clearDepth = 0.0f; // the far plane in reversed depth
    LoadOp stencilLoad = LoadOp::DontCare;
    StoreOp stencilStore = StoreOp::DontCare;
    std::uint8_t clearStencil = 0;
    bool cycle = false;
};

struct TextureSamplerBinding {
    TextureRef texture;
    SamplerRef sampler;
};

struct BufferBinding {
    BufferRef buffer;
    std::uint32_t offset = 0;
};

struct BlitDesc {
    TextureRegion source{}; // z and depth are not used: one layer or 3D slice (layer)
    TextureRegion destination{};
    LoadOp load = LoadOp::DontCare; // what the destination outside the blitted region keeps
    Color clear{};
    Filter filter = Filter::Linear;
    bool cycle = false;
};

enum class RayInstanceFlags : std::uint8_t {
    None = 0,           // the geometry decides: opaque
    Opaque = 1 << 0,    // hits are committed without the shader seeing them as candidates
    NonOpaque = 1 << 1, // every hit is a candidate the shader commits or ignores (alpha tests, transmittance)
};
QUENCH_FLAGS(RayInstanceFlags)

// One instance of a top-level acceleration structure. Front faces (CommittedTriangleFrontFace()) are
// counter-clockwise in object space, as the engine's meshes; a mirroring transform keeps them front-facing.
struct RayInstance {
    const AccelerationStructure* bottomLevel = nullptr;
    // Object to world: the three rows of a 3 x 4 matrix, with a volume: leave out an instance squashed into a plane, a
    // line or a point. A refit with one in it can lose others on Metal (macOS 27.2).
    std::array<float, 12> transform{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    std::uint32_t id = 0; // what shaders read as CandidateInstanceID() / CommittedInstanceID(); 24 bits
    std::uint8_t mask = 0xFF;
    RayInstanceFlags flags = RayInstanceFlags::None;
};

// Upscaler inputs and output, sizes as the upscaler was created for. Temporal upscaling also takes the depth, the
// motion and the projection's jitter of the frame; temporal denoised upscaling also its G-buffer and camera.
struct UpscaleDesc {
    TextureRef color{}; // inputs: TextureUsage::Sampled
    TextureRef depth{};
    TextureRef motion{};
    TextureRef output{}; // TextureUsage::ShaderWrite | Sampled (MetalFX also reads it)
    // Temporal denoised, at the input size: albedos, the world-space normal and the roughness of the frame.
    TextureRef diffuseAlbedo{};
    TextureRef specularAlbedo{};
    TextureRef normal{};
    TextureRef roughness{};
    float jitterX = 0.0f; // how far the jitter moved the image, in input pixels (+x right, +y down)
    float jitterY = 0.0f;
    float motionScaleX = 1.0f; // turns the motion texture's values into input pixels toward the previous frame
    float motionScaleY = 1.0f;
    // Temporal denoised: the frame's camera, column-major (glm::mat4 memory).
    std::array<float, 16> worldToView{};
    std::array<float, 16> viewToClip{};
    // Temporal types: the factor the color is multiplied by before tone mapping (MetalFX's exposure); above 0.
    float exposure = 1.0f;
    bool reset = false; // forget the history (camera cut, resize)
};

class RenderPass {
public:
    RenderPass() = default;
    ~RenderPass() { end(); }
    RenderPass(RenderPass&& other) noexcept;
    RenderPass& operator=(RenderPass&& other) noexcept;
    RenderPass(const RenderPass&) = delete;
    RenderPass& operator=(const RenderPass&) = delete;

    explicit operator bool() const { return m_native != nullptr; }
    void end();

    // The pipeline must match the pass: color formats, depth format and sample count.
    void bindPipeline(const GraphicsPipeline& pipeline);
    void setViewport(const Viewport& viewport);
    void setScissor(const Rect& scissor);
    void setBlendConstants(const Color& color);

    void bindVertexBuffers(std::uint32_t firstSlot, std::span<const BufferBinding> buffers);
    void bindVertexBuffer(std::uint32_t slot, const BufferBinding& buffer) { bindVertexBuffers(slot, {&buffer, 1}); }
    void bindIndexBuffer(const BufferBinding& buffer, IndexFormat format);
    void bindSamplers(ShaderStage stage, std::uint32_t firstSlot, std::span<const TextureSamplerBinding> bindings);
    void bindSampler(ShaderStage stage, std::uint32_t slot, const TextureSamplerBinding& binding) {
        bindSamplers(stage, slot, {&binding, 1});
    }
    void bindStorageBuffers(ShaderStage stage, std::uint32_t firstSlot, std::span<const BufferRef> buffers);
    void bindStorageTextures(ShaderStage stage, std::uint32_t firstSlot, std::span<const TextureRef> textures);
    // A top level for ray queries (Caps::rayTracing), slot n of the stage's acceleration structures (the
    // shader's RaytracingAccelerationStructure registers in order, after its storage buffers).
    void bindAccelerationStructure(ShaderStage stage, std::uint32_t slot, const AccelerationStructure& topLevel);

    // Uniform data for the following draws (also of later passes in this command buffer).
    void pushUniforms(ShaderStage stage, std::uint32_t slot, const void* data, std::uint32_t size);
    template <class T>
    void pushUniforms(ShaderStage stage, std::uint32_t slot, const T& data) {
        static_assert(sizeof(T) % 16 == 0, "uniform blocks are made of 16-byte members (vec4, mat4)");
        pushUniforms(stage, slot, &data, sizeof(T));
    }

    void draw(std::uint32_t vertexCount, std::uint32_t instanceCount = 1, std::uint32_t firstVertex = 0,
              std::uint32_t firstInstance = 0);
    void drawIndexed(std::uint32_t indexCount, std::uint32_t instanceCount = 1, std::uint32_t firstIndex = 0,
                     std::int32_t vertexOffset = 0, std::uint32_t firstInstance = 0);
    // The buffer holds drawCount commands of 4 (draw) or 5 (drawIndexed) uint32 values, as in Vulkan and Metal.
    void drawIndirect(const BufferRef& buffer, std::uint32_t offset, std::uint32_t drawCount);
    // Returns false if the bound pipeline needs the ordinary indirect path.
    bool drawIndexedList(std::uint32_t first, std::uint32_t count);
    void drawIndexedIndirect(const BufferRef& buffer, std::uint32_t offset, std::uint32_t drawCount);

private:
    friend class CommandBuffer;
    CommandBuffer* m_commands = nullptr;
    void* m_native = nullptr;
    detail::PipelineInfo m_targets{};
    bool m_pipelineBound = false;
};

class CopyPass {
public:
    CopyPass() = default;
    ~CopyPass() { end(); }
    CopyPass(CopyPass&& other) noexcept;
    CopyPass& operator=(CopyPass&& other) noexcept;
    CopyPass(const CopyPass&) = delete;
    CopyPass& operator=(const CopyPass&) = delete;

    explicit operator bool() const { return m_native != nullptr; }
    void end();

    // cycle: write to fresh memory if the GPU may still use the destination (data replaced every frame).
    void upload(const TransferBuffer& source, std::uint32_t sourceOffset, const BufferRef& destination,
                std::uint32_t destinationOffset, std::uint32_t size, bool cycle = false);
    // The source rows are tightly packed (block rows for compressed formats).
    void upload(const TransferBuffer& source, std::uint32_t sourceOffset, const TextureRegion& destination,
                bool cycle = false);
    void download(const TextureRegion& source, const TransferBuffer& destination, std::uint32_t destinationOffset);
    void download(const BufferRef& source, std::uint32_t sourceOffset, std::uint32_t size,
                  const TransferBuffer& destination, std::uint32_t destinationOffset);
    void copy(const BufferRef& source, std::uint32_t sourceOffset, const BufferRef& destination,
              std::uint32_t destinationOffset, std::uint32_t size, bool cycle = false);
    // Copies the source region; the destination takes its texture, level, layer and position (not its size).
    void copy(const TextureRegion& source, const TextureRegion& destination, bool cycle = false);

private:
    friend class CommandBuffer;
    CommandBuffer* m_commands = nullptr;
    void* m_native = nullptr;
};

// A buffer a compute pass writes (BufferUsage::ComputeStorageWrite), bound for the whole pass.
struct StorageBufferWrite {
    BufferRef buffer{};
    bool cycle = false; // write to fresh memory if the GPU may still use the buffer (data replaced every frame)
};

// Compute work between render and copy passes. Commands after the pass see what it wrote.
class ComputePass {
public:
    ComputePass() = default;
    ~ComputePass() { end(); }
    ComputePass(ComputePass&& other) noexcept;
    ComputePass& operator=(ComputePass&& other) noexcept;
    ComputePass(const ComputePass&) = delete;
    ComputePass& operator=(const ComputePass&) = delete;

    explicit operator bool() const { return m_native != nullptr; }
    void end();

    void bindPipeline(const ComputePipeline& pipeline);
    void bindSampler(std::uint32_t slot, const TextureSamplerBinding& binding);
    // Read-only storage buffers (BufferUsage::ComputeStorageRead) in slot order after the shader's samplers.
    void bindStorageBuffers(std::uint32_t firstSlot, std::span<const BufferRef> buffers);
    // A top level for ray queries (Caps::rayTracing), as RenderPass::bindAccelerationStructure.
    void bindAccelerationStructure(std::uint32_t slot, const AccelerationStructure& topLevel);
    void pushUniforms(std::uint32_t slot, const void* data, std::uint32_t size);
    template <class T>
    void pushUniforms(std::uint32_t slot, const T& data) {
        static_assert(sizeof(T) % 16 == 0, "uniform blocks are made of 16-byte members (vec4, mat4)");
        pushUniforms(slot, &data, sizeof(T));
    }
    // Thread groups of the pipeline's [numthreads] size.
    void dispatch(std::uint32_t groupsX, std::uint32_t groupsY = 1, std::uint32_t groupsZ = 1);

private:
    friend class CommandBuffer;
    CommandBuffer* m_commands = nullptr;
    void* m_native = nullptr;
    bool m_pipelineBound = false;
};

// Builds and updates acceleration structures (Caps::rayTracing). A top level built in the pass sees the bottom
// levels built, refitted or compacted before it in the same pass; later passes see all of them.
class AccelerationStructurePass {
public:
    AccelerationStructurePass() = default;
    ~AccelerationStructurePass() { end(); }
    AccelerationStructurePass(AccelerationStructurePass&& other) noexcept;
    AccelerationStructurePass& operator=(AccelerationStructurePass&& other) noexcept;
    AccelerationStructurePass(const AccelerationStructurePass&) = delete;
    AccelerationStructurePass& operator=(const AccelerationStructurePass&) = delete;

    explicit operator bool() const { return m_native != nullptr; }
    void end();

    // A bottom level from its triangles (at most the counts it was created for).
    void build(const AccelerationStructure& bottomLevel, const RayGeometry& geometry);
    // Moves the vertices of a built bottom level (created with allowRefit): the same triangles, new positions.
    // Faster than a build; the structure degrades when vertices move far from where it was built.
    void refit(const AccelerationStructure& bottomLevel, const RayGeometry& geometry);
    // A top level from instances of built bottom levels (at most instanceCapacity).
    void build(const AccelerationStructure& topLevel, std::span<const RayInstance> instances);
    // New transforms, masks, ids and flags for a top level created with allowRefit: the same bottom levels in the
    // same order as its last build. Faster than a build; the structure degrades when instances move far from where it
    // was built. Builds instead when the bottom levels differ, before the first build or without allowRefit.
    void refit(const AccelerationStructure& topLevel, std::span<const RayInstance> instances);

    // Compaction of a built bottom level that no longer changes (static meshes). queryCompactedSize records writing
    // the size its compacted copy needs (Device::compactedSize, once the command buffer has completed);
    // copyAndCompact copies it into a bottom level created with that AccelerationStructureDesc::compactedSize, which
    // top levels then use instead.
    void queryCompactedSize(const AccelerationStructure& bottomLevel);
    void copyAndCompact(const AccelerationStructure& source, const AccelerationStructure& destination);

private:
    friend class CommandBuffer;
    CommandBuffer* m_commands = nullptr;
    void* m_native = nullptr;
};

class CommandBuffer {
public:
    CommandBuffer() = default;
    // A command buffer that was not submitted is cancelled.
    ~CommandBuffer();
    CommandBuffer(CommandBuffer&& other) noexcept;
    CommandBuffer& operator=(CommandBuffer&& other) noexcept;
    CommandBuffer(const CommandBuffer&) = delete;
    CommandBuffer& operator=(const CommandBuffer&) = delete;

    explicit operator bool() const { return m_native != nullptr; }

    RenderPass beginRenderPass(std::span<const ColorTarget> colors, const DepthTarget* depth = nullptr);
    RenderPass beginRenderPass(const ColorTarget& color, const DepthTarget* depth = nullptr) {
        return beginRenderPass({&color, 1}, depth);
    }
    CopyPass beginCopyPass();
    // Encode indexed triangle commands for subsequent drawIndexedList calls. Each
    // record is five words as in drawIndexedIndirect. Indices must be uint32.
    // The next successful prepare replaces the list for subsequent passes.
    bool prepareIndexedList(const BufferRef& arguments, const BufferRef& indices, std::uint32_t count);
    // `writes`: the read-write storage buffers in slot order (at most 8).
    ComputePass beginComputePass(std::span<const StorageBufferWrite> writes);
    // Caps::rayTracing.
    AccelerationStructurePass beginAccelerationStructurePass();

    // Uniform data for the following draws (or dispatches: ShaderStage::Compute), outside a pass.
    void pushUniforms(ShaderStage stage, std::uint32_t slot, const void* data, std::uint32_t size);
    template <class T>
    void pushUniforms(ShaderStage stage, std::uint32_t slot, const T& data) {
        static_assert(sizeof(T) % 16 == 0, "uniform blocks are made of 16-byte members (vec4, mat4)");
        pushUniforms(stage, slot, &data, sizeof(T));
    }

    // Fills levels 1.. from level 0 (linear filter). The texture needs Sampled and ColorTarget usage. Outside passes.
    void generateMipmaps(const TextureRef& texture);
    // Scaled copy between textures of any formats the GPU can render to. Outside passes.
    void blit(const BlitDesc& blit);
    // Writes the upscaled frame into desc.output (Caps::spatialUpscaling or Caps::temporalUpscaling). Outside passes.
    void upscale(const Upscaler& upscaler, const UpscaleDesc& desc);

    // Waits until the window's swapchain has a free texture and acquires it (a color target the size of the
    // window's pixels). Empty when the window is minimized or hidden: skip the drawing to it and submit anyway.
    // Called on the window's thread; afterwards the command buffer must be submitted, not cancelled.
    TextureRef acquireSwapchainTexture(SDL_Window* window);

    // Names shown in GPU captures (Xcode, RenderDoc).
    void pushDebugGroup(const char* name);
    void popDebugGroup();
    void insertDebugLabel(const char* text);

    // A range of passes whose GPU time Device::gpuTimings reports after submitWithFence (Caps::gpuPassTiming, and
    // Device::setPassTiming on when the command buffer was acquired; otherwise these do nothing). Outside passes;
    // ranges nest, the name is copied.
    void beginTiming(const char* name);
    void endTiming();

    Result<void> submit();
    // Also returns a fence to wait for completion or read the GPU time (Device::gpuMilliseconds).
    Result<Fence> submitWithFence();
    void cancel();
    // A fence of this command buffer before its submit, e.g. for a download recorded into a frame's command buffer,
    // which the app submits: signalled once the command buffer, submitted by submit or submitWithFence, has
    // completed (the same fence as submitWithFence's). Not signalled before the submit (waiting then is a
    // programming error), and never after a cancel.
    Fence completionFence();

private:
    friend class Device;
    friend class RenderPass;
    friend class CopyPass;
    friend class ComputePass;
    friend class AccelerationStructurePass;
    void dropCompletion();
    detail::DeviceImpl* m_device = nullptr;
    void* m_native = nullptr;
    bool m_passOpen = false;
    bool m_swapchainAcquired = false;
    bool m_timed = false;         // beginTiming records ranges
    void* m_completion = nullptr; // completionFence's detail::SharedFence, one handle of it until the submit
};

} // namespace quench::gpu
