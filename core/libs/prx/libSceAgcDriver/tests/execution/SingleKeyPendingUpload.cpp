#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DccMetadata.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestTextureResource.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ShaderResources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Texture.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "VulkanTestDevice.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace AgcDriver {

struct VulkanDeviceTestAccess {
    static Graphics::Context ContextOf(const VulkanDevice& device) { return device.graphicsContext(); }
};

}

namespace {

using AgcDriver::Graphics::DccKeys;
using AgcDriver::Graphics::Require;
using AgcDriver::Graphics::StorageTexture;

constexpr std::uint32_t Side = 128;
constexpr std::uint32_t Format8888Unorm = 56;
constexpr std::uint32_t TileRenderTarget64KB = 0x1b;
constexpr std::uint32_t Type2D = 9;
constexpr std::size_t SurfaceBytes = 65536;
constexpr std::size_t KeyBytes = SurfaceBytes / 256;
constexpr std::size_t FilledBytes = SurfaceBytes / 2;
constexpr std::size_t PendingTexels = 0;
constexpr std::size_t PendingKeys = SurfaceBytes;
constexpr std::size_t ReferenceTexels = 2 * SurfaceBytes;
constexpr std::size_t ReferenceKeys = 3 * SurfaceBytes;
constexpr std::size_t BlockBytes = 4 * SurfaceBytes;
constexpr std::size_t ArenaBytes = BlockBytes;
constexpr std::array<std::uint32_t, 4> Pattern{0x11223344u, 0x55667788u, 0x99aabbccu, 0xddeeff00u};

std::uint64_t AddressOf(const void* data) {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data));
}

class GuestBlock {
public:
    GuestBlock() {
#ifdef _WIN32
        block = static_cast<std::uint8_t*>(GuestArena::GuestArenaAllocate_nid_postfix(ArenaBytes, 65536));
        if (block != nullptr) GuestArena::GuestArenaCommit_nid_postfix(block, ArenaBytes, PAGE_READWRITE, ArenaBytes);
#else
        constexpr std::uintptr_t alignment = 65536;
        void* mapped = mmap(nullptr, ArenaBytes + alignment, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapped != MAP_FAILED) {
            const auto begin = reinterpret_cast<std::uintptr_t>(mapped);
            const auto aligned = (begin + alignment - 1) & ~(alignment - 1);
            if (aligned != begin) munmap(mapped, aligned - begin);
            if (aligned + ArenaBytes != begin + ArenaBytes + alignment) munmap(reinterpret_cast<void*>(aligned + ArenaBytes), begin + alignment - aligned);
            block = reinterpret_cast<std::uint8_t*>(aligned);
            GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(block, ArenaBytes);
        }
#endif
        Require(block != nullptr, "single-key pending upload: cannot allocate the guest block");
        Require(AgcDriver::GuestMemory::Watched(AddressOf(block), BlockBytes), "single-key pending upload: the guest block is not write-watched");
        GuestAllocations::Mutation().Add(block, BlockBytes, true, true, true);
    }

    ~GuestBlock() {
        GuestAllocations::Mutation().Remove(block);
#ifdef _WIN32
        GuestArena::GuestArenaReset_nid_postfix(block, ArenaBytes);
        GuestArena::GuestArenaRelease_nid_postfix(block, ArenaBytes);
#else
        munmap(block, ArenaBytes);
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(block, ArenaBytes);
#endif
    }

    GuestBlock(const GuestBlock&) = delete;
    GuestBlock& operator=(const GuestBlock&) = delete;

    std::uint8_t* Data() { return block; }

private:
    std::uint8_t* block = nullptr;
};

std::array<std::uint32_t, 8> TextureDescriptor(const std::uint8_t* texels, const std::uint8_t* keys) {
    const auto address = AddressOf(texels);
    const auto meta = AddressOf(keys) >> 8u;
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (Format8888Unorm << 20u) | (((Side - 1u) & 3u) << 30u),
        ((Side - 1u) >> 2u) | ((Side - 1u) << 14u),
        0xfacu | (TileRenderTarget64KB << 20u) | (Type2D << 28u),
        0u,
        0u,
        (1u << 20u) | (1u << 21u) | (static_cast<std::uint32_t>(meta & 0xffu) << 24u),
        static_cast<std::uint32_t>(meta >> 8u),
    };
}

std::vector<std::byte> ReadImage(const AgcDriver::Graphics::Context& context, const StorageTexture& image) {
    const auto bytes = static_cast<std::size_t>(Side) * Side * 4u;
    AgcDriver::Graphics::Buffer readback(context, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    AgcDriver::Graphics::CommandBatch batch(context);
    const VkMemoryBarrier toTransfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT};
    context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(batch.Handle(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &toTransfer, 0, nullptr, 0, nullptr);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {Side, Side, 1};
    context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(batch.Handle(), image.Image(), VK_IMAGE_LAYOUT_GENERAL, readback.Handle(), 1, &region);
    const VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(batch.Handle(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0, nullptr);
    batch.SubmitAndWait();
    return {readback.Bytes().begin(), readback.Bytes().end()};
}

void ExpandSingleBlocks(std::uint8_t* bytes) {
    for (std::size_t block = 0; block < SurfaceBytes; block += 256) {
        for (std::size_t at = 4; at < 256; at += 4) std::memcpy(bytes + block + at, bytes + block, 4);
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        const auto context = AgcDriver::VulkanDeviceTestAccess::ContextOf(*device);
        GuestBlock block;
        auto* base = block.Data();
        for (std::size_t index = 0; index < SurfaceBytes; ++index) base[PendingTexels + index] = static_cast<std::uint8_t>(index * 37u + (index >> 8u) * 11u + 5u);
        std::memset(base + PendingKeys, 0x10, KeyBytes);
        std::memcpy(base + ReferenceTexels, base + PendingTexels, SurfaceBytes);
        for (std::size_t at = 0; at < FilledBytes; at += sizeof(Pattern)) std::memcpy(base + ReferenceTexels + at, Pattern.data(), sizeof(Pattern));
        ExpandSingleBlocks(base + ReferenceTexels);
        std::memset(base + ReferenceKeys, 0xff, KeyBytes);
        const auto pendingResource = AgcDriver::Graphics::DecodeTextureResource(TextureDescriptor(base + PendingTexels, base + PendingKeys));
        const auto referenceResource = AgcDriver::Graphics::DecodeTextureResource(TextureDescriptor(base + ReferenceTexels, base + ReferenceKeys));
        Require(context.detiler != nullptr, "single-key pending upload: the device has no texture detiler");
        std::vector<std::byte> pending;
        std::vector<std::byte> reference;
        {
            std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
            AgcDriver::GuestMemory::BumpCollectEpoch();
            Require(AgcDriver::Graphics::TextureClearKeys(pendingResource, SurfaceBytes) == DccKeys::ClearSingle, "single-key pending upload: the 0x10 key bytes do not read single-key");
            Require(AgcDriver::Graphics::TextureClearKeys(referenceResource, SurfaceBytes) == DccKeys::Uncompressed, "single-key pending upload: the 0xff key bytes do not read uncompressed");
            Require(AgcDriver::Graphics::HostImportFor(context, AddressOf(base), BlockBytes) != nullptr, "single-key pending upload: the guest block cannot be imported");
            const bool importWatched = AgcDriver::GuestMemory::Watched(AddressOf(base), BlockBytes);
            Require(device->FillBuffer(AddressOf(base + PendingTexels), FilledBytes, Pattern), "single-key pending upload: the fill over the texels was not recorded on the GPU");
            Require(device->OpenWriteOverlaps(AddressOf(base + PendingTexels), FilledBytes), "single-key pending upload: the fill is not pending in the open batch");
            const auto pendingImage = StorageTexture::Create(context, *context.detiler, pendingResource, 0);
            Require(!importWatched || device->OpenWriteOverlaps(AddressOf(base + PendingTexels), FilledBytes), "single-key pending upload: the upload waited for the pending fill instead of recording after it");
            const auto referenceImage = StorageTexture::Create(context, *context.detiler, referenceResource, 0);
            device->WaitIdle();
            pending = ReadImage(context, *pendingImage);
            reference = ReadImage(context, *referenceImage);
        }
        Require(pending.size() == reference.size(), "single-key pending upload: the two images read back different sizes");
        for (std::size_t at = 0; at < pending.size(); at += 4) {
            if (std::memcmp(pending.data() + at, reference.data() + at, 4) == 0) continue;
            const auto texel = at / 4;
            Require(false, "single-key pending upload: texel " + std::to_string(texel % Side) + "," + std::to_string(texel / Side) + " differs from the uncompressed surface holding the filled, expanded blocks");
        }
        {
            std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
            AgcDriver::Graphics::FlushCachedTextures(device->Device());
        }
        device->WaitIdle();
        std::puts("single-key pending upload tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
