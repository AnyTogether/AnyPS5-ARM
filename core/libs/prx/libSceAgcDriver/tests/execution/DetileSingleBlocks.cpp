#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include "VulkanTestDevice.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

namespace AgcDriver {

struct VulkanDeviceTestAccess {
    static Graphics::Context ContextOf(const VulkanDevice& device) { return device.graphicsContext(); }
};

}

namespace {

using namespace AgcDriver::Graphics;

constexpr std::size_t KeyBytes = 256;

void expandSingleBlocks(std::byte* bytes, std::size_t size, std::size_t elementBytes) {
    for (std::size_t block = 0; block < size; block += KeyBytes) {
        const auto blockBytes = std::min(KeyBytes, size - block);
        for (std::size_t at = elementBytes; at < blockBytes; at += elementBytes) std::memcpy(bytes + block + at, bytes + block, std::min(elementBytes, blockBytes - at));
    }
}

void submit(const Context& context, CommandBatch& batch) {
    const VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(batch.Handle(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0, nullptr);
    batch.SubmitAndWait();
}

void compare(const Context& context, TextureDetiler& detiler, TextureTileMode mode, std::uint32_t bytes, std::uint64_t surfaceStart, std::uint64_t mipOffset) {
    const auto block = ThinBlockLayout(mode, bytes);
    const auto width = block[1] * 3u;
    const auto height = block[2] * 2u;
    const auto mip = ComputeElementMipLayout(mode, bytes, width, height, 1u).front();
    const auto what = "tile mode " + std::to_string(static_cast<int>(mode)) + " at " + std::to_string(bytes) + " bytes, surface at " + std::to_string(surfaceStart) + ", mip at " + std::to_string(mipOffset);
    const auto sourceOffset = surfaceStart + mipOffset;
    const auto size = static_cast<std::size_t>(sourceOffset + mip.tiledSize);
    Buffer raw(context, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer expanded(context, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer got(context, static_cast<std::size_t>(mip.linearSize), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer want(context, static_cast<std::size_t>(mip.linearSize), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    std::uint32_t seed = 0x9e3779b9u ^ bytes ^ static_cast<std::uint32_t>(surfaceStart * 31u + mipOffset);
    for (auto& value : raw.Bytes()) {
        seed = seed * 1664525u + 1013904223u;
        value = static_cast<std::byte>(seed >> 24);
    }
    std::memcpy(expanded.Bytes().data(), raw.Bytes().data(), size);
    expandSingleBlocks(expanded.Bytes().data() + surfaceStart, size - static_cast<std::size_t>(surfaceStart), bytes);
    std::memset(got.Bytes().data(), 0xcd, got.Bytes().size());
    std::memset(want.Bytes().data(), 0x5a, want.Bytes().size());
    CommandBatch batch(context);
    detiler.BeginBatch();
    detiler.Dispatch(batch.Handle(), mode, bytes, expanded.Handle(), sourceOffset, want.Handle(), 0, mip);
    detiler.Dispatch(batch.Handle(), mode, bytes, raw.Handle(), sourceOffset, got.Handle(), 0, mip, false, 0, false, {.singleBlocks = true, .singleBlockOffset = mipOffset});
    submit(context, batch);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto at = static_cast<std::size_t>(y) * mip.pitchBytes + static_cast<std::size_t>(x) * bytes;
            if (std::memcmp(got.Bytes().data() + at, want.Bytes().data() + at, bytes) != 0) Require(false, what + ": element " + std::to_string(x) + "," + std::to_string(y) + " differs from the detile of the CPU-expanded blocks");
        }
    }
}

}

int main() {
    try {
        auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        {
            auto context = AgcDriver::VulkanDeviceTestAccess::ContextOf(*device);
            TextureDetiler detiler(context);
            using enum TextureTileMode;
            for (const auto mode : {kStandard256B, kStandard4KB, kD4KBX}) {
                for (const auto bytes : {4u, 8u, 16u}) {
                    compare(context, detiler, mode, bytes, 0, 0);
                    compare(context, detiler, mode, bytes, 48, 512);
                    compare(context, detiler, mode, bytes, 256, 4096);
                }
            }
            device->WaitIdle();
        }
        device.reset();
        std::puts("detile single-block tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
