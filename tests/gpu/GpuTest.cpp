#include "GpuTest.h"

#include "core/Platform.h"

#define SDL_MAIN_HANDLED // SDL_SetMainReady only; the harness has its own main()
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

namespace quench::test {

std::optional<gpu::Device> createGpuDevice() {
#if QUENCH_PLATFORM_IOS
    // Test executables have a plain main() (spawned through simctl), not SDL_main; apps get this from SDL's main
    // callbacks.
    SDL_SetMainReady();
#endif
    const char* expected = std::getenv("QUENCH_TEST_GPU_DRIVER");
    Result<gpu::Device> device = gpu::Device::create({.debug = true});
    if (!device) {
        CHECK(!expected, "the %s device failed: %s", expected, device.error().c_str());
        if (!expected) std::printf("  no GPU device: %s\n", device.error().c_str());
        return std::nullopt;
    }
    CHECK(!expected || device->caps().driver == expected, "driver %s, expected %s", device->caps().driver.c_str(),
          expected);
    if (expected) {
        // No silent fallback: the backend QUENCH_GPU_BACKEND names, else the default one for the driver.
        gpu::Backend backend = std::strcmp(expected, "metal") == 0 ? gpu::defaultBackend() : gpu::Backend::SdlGpu;
        if (const char* env = std::getenv("QUENCH_GPU_BACKEND"); env && *env)
            backend = std::strcmp(env, "metal") == 0 ? gpu::Backend::Metal : gpu::Backend::SdlGpu;
        CHECK(device->caps().backend == backend, "backend %s, expected %s", gpu::backendName(device->caps().backend),
              gpu::backendName(backend));
    }
    return std::move(device).value();
}

std::vector<Rgba8> readRgba8(gpu::Device& device, const gpu::Texture& texture) {
    CHECK(texture.desc().format == gpu::TextureFormat::Rgba8Unorm, "format %s",
          gpu::formatInfo(texture.desc().format).name);
    Result<std::vector<std::byte>> bytes = device.download({.texture = texture});
    if (!bytes) {
        CHECK(false, "download: %s", bytes.error().c_str());
        return {};
    }
    std::vector<Rgba8> pixels(bytes->size() / 4);
    std::memcpy(pixels.data(), bytes->data(), pixels.size() * 4);
    return pixels;
}

void saveImages(const char* name, std::initializer_list<const std::vector<Rgba8>*> images, std::uint32_t width) {
    const char* folder = std::getenv("QUENCH_TEST_IMAGES");
    if (!folder || !*folder || width == 0 || images.size() == 0) return;
    constexpr std::uint32_t kZoom = 8, kHeader = 54;
    const std::uint32_t height = std::uint32_t((*images.begin())->size() / width);
    const std::uint32_t w = width * kZoom * std::uint32_t(images.size()), h = height * kZoom;
    const std::uint32_t row = (w * 3 + 3) / 4 * 4;
    std::vector<unsigned char> file(kHeader + std::size_t(row) * h);
    const auto put = [&file](std::size_t at, std::uint32_t value) {
        for (std::size_t i = 0; i < 4; ++i) file[at + i] = static_cast<unsigned char>(value >> (8 * i));
    };
    file[0] = 'B', file[1] = 'M';
    put(2, std::uint32_t(file.size())), put(10, kHeader), put(14, 40), put(18, w), put(22, h);
    put(26, 1u | 24u << 16); // one plane, 24 bits a pixel
    for (std::uint32_t y = 0; y < h; ++y)
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::vector<Rgba8>& image = **(images.begin() + x / (width * kZoom));
            const std::size_t from = std::size_t(y / kZoom) * width + x / kZoom % width;
            const Rgba8 c = from < image.size() ? image[from] : Rgba8{255, 0, 255, 255};
            const std::size_t to = kHeader + std::size_t(h - 1 - y) * row + std::size_t(x) * 3; // rows from the bottom
            file[to] = c.b, file[to + 1] = c.g, file[to + 2] = c.r;
        }
    const std::string path = std::string(folder) + "/" + name + ".bmp";
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
    std::printf("  images: %s%s\n", path.c_str(), out ? "" : " (not written)");
}

bool near(Rgba8 a, Rgba8 b, int tolerance) {
    return std::abs(a.r - b.r) <= tolerance && std::abs(a.g - b.g) <= tolerance && std::abs(a.b - b.b) <= tolerance &&
           std::abs(a.a - b.a) <= tolerance;
}

} // namespace quench::test
