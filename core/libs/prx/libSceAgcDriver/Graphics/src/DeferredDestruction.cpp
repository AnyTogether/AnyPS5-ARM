#include "prx/libSceAgcDriver/Graphics/include/DeferredDestruction.hpp"
#include "prx/libSceAgcDriver/Graphics/include/MemoryAccounting.hpp"
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace AgcDriver::Graphics {

namespace {

constexpr std::size_t DrainObjects = 4096;
constexpr auto DrainAge = std::chrono::seconds(1);

struct Submitted {
    VkFence fence = VK_NULL_HANDLE;
    bool known = false;
};

struct Deferred {
    PFN_vkDestroyBuffer destroyBuffer = nullptr;
    PFN_vkFreeMemory freeMemory = nullptr;
    std::vector<VkBuffer> buffers;
    std::vector<VkDeviceMemory> memory;
    std::chrono::steady_clock::time_point oldest{};
};

struct Registry {
    std::mutex mutex;
    std::unordered_map<VkDevice, Deferred> devices;
    std::unordered_map<VkDevice, PFN_vkGetDeviceProcAddr> resolvers;
    PFN_vkGetDeviceProcAddr latest = nullptr;
    PFN_vkQueueSubmit queueSubmit = nullptr;
    PFN_vkDestroyFence destroyFence = nullptr;
    std::unordered_map<VkQueue, Submitted> queues;
    std::size_t submitting = 0;
};

Registry& registry() {
    static auto& state = *new Registry();
    return state;
}

PFN_vkGetDeviceProcAddr resolverFor(VkDevice device) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.resolvers.find(device);
    return found == state.resolvers.end() ? state.latest : found->second;
}

void destroyAll(VkDevice device, const Deferred& deferred) noexcept {
    for (const auto buffer : deferred.buffers) deferred.destroyBuffer(device, buffer, nullptr);
    for (const auto memory : deferred.memory) MemoryAccounting::Free(deferred.freeMemory, device, memory);
}

template<typename THandle>
bool defer(VkDevice device, THandle handle, std::vector<THandle> Deferred::*list) noexcept {
    try {
        auto& state = registry();
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(device);
        if (found == state.devices.end()) return false;
        auto& deferred = found->second;
        if (deferred.buffers.empty() && deferred.memory.empty()) deferred.oldest = std::chrono::steady_clock::now();
        (deferred.*list).push_back(handle);
        return true;
    } catch (...) {
        return false;
    }
}

VKAPI_ATTR void VKAPI_CALL deferredDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks* allocator) {
    if (buffer == VK_NULL_HANDLE || defer(device, buffer, &Deferred::buffers)) return;
    reinterpret_cast<PFN_vkDestroyBuffer>(resolverFor(device)(device, "vkDestroyBuffer"))(device, buffer, allocator);
}

VKAPI_ATTR void VKAPI_CALL deferredFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* allocator) {
    if (memory == VK_NULL_HANDLE || defer(device, memory, &Deferred::memory)) return;
    MemoryAccounting::Free(reinterpret_cast<PFN_vkFreeMemory>(resolverFor(device)(device, "vkFreeMemory")), device, memory, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL trackedQueueSubmit(VkQueue queue, std::uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    auto& state = registry();
    PFN_vkQueueSubmit submit = nullptr;
    {
        std::lock_guard lock(state.mutex);
        submit = state.queueSubmit;
        ++state.submitting;
    }
    const auto result = submit(queue, count, submits, fence);
    std::lock_guard lock(state.mutex);
    --state.submitting;
    if (result == VK_SUCCESS) state.queues[queue] = {fence, fence != VK_NULL_HANDLE};
    else state.queues[queue].known = false;
    return result;
}

VKAPI_ATTR void VKAPI_CALL trackedDestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks* allocator) {
    auto& state = registry();
    PFN_vkDestroyFence destroy = nullptr;
    {
        std::lock_guard lock(state.mutex);
        destroy = state.destroyFence;
        for (auto& [queue, submitted] : state.queues) {
            if (fence != VK_NULL_HANDLE && submitted.fence == fence) submitted = {};
        }
    }
    destroy(device, fence, allocator);
}

PFN_vkVoidFunction trackedSubmissionProc(VkDevice device, const char* name) {
    const bool submit = std::strcmp(name, "vkQueueSubmit") == 0;
    if (!submit && std::strcmp(name, "vkDestroyFence") != 0) return nullptr;
    const auto real = resolverFor(device)(device, name);
    if (real == nullptr) return nullptr;
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    if (submit) {
        const auto function = reinterpret_cast<PFN_vkQueueSubmit>(real);
        if (state.queueSubmit != nullptr && state.queueSubmit != function) return real;
        state.queueSubmit = function;
        return reinterpret_cast<PFN_vkVoidFunction>(&trackedQueueSubmit);
    }
    const auto function = reinterpret_cast<PFN_vkDestroyFence>(real);
    if (state.destroyFence != nullptr && state.destroyFence != function) return real;
    state.destroyFence = function;
    return reinterpret_cast<PFN_vkVoidFunction>(&trackedDestroyFence);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL submissionTrackingProc(VkDevice device, const char* name) {
    if (const auto tracked = trackedSubmissionProc(device, name)) return tracked;
    return resolverFor(device)(device, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL deferringDeviceProc(VkDevice device, const char* name) {
    if (std::strcmp(name, "vkDestroyBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&deferredDestroyBuffer);
    if (std::strcmp(name, "vkFreeMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&deferredFreeMemory);
    return submissionTrackingProc(device, name);
}

bool queuesIdle(VkDevice device, PFN_vkGetFenceStatus fenceStatus, const Registry& state) {
    if (state.submitting != 0 || state.devices.size() != 1) return false;
    for (const auto& [queue, submitted] : state.queues) {
        if (!submitted.known || fenceStatus(device, submitted.fence) != VK_SUCCESS) return false;
    }
    return true;
}

}

PFN_vkGetDeviceProcAddr DeferDestructionToIdle(VkDevice device, PFN_vkGetDeviceProcAddr resolver) {
    if (device == VK_NULL_HANDLE || resolver == nullptr) throw std::invalid_argument("AGC graphics: deferred destruction needs a device and its resolver");
    Deferred deferred;
    deferred.destroyBuffer = reinterpret_cast<PFN_vkDestroyBuffer>(resolver(device, "vkDestroyBuffer"));
    deferred.freeMemory = reinterpret_cast<PFN_vkFreeMemory>(resolver(device, "vkFreeMemory"));
    if (deferred.destroyBuffer == nullptr || deferred.freeMemory == nullptr) throw std::runtime_error("AGC graphics: missing Vulkan function: vkDestroyBuffer or vkFreeMemory");
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    if (!state.devices.empty() && state.latest != resolver) throw std::runtime_error("AGC graphics: deferred destruction found two different device resolvers");
    if (!state.devices.emplace(device, std::move(deferred)).second) throw std::runtime_error("AGC graphics: deferred destruction was set up twice for one device");
    state.resolvers.insert_or_assign(device, resolver);
    state.latest = resolver;
    return &deferringDeviceProc;
}

void DestroyDeferredAtIdle(const Context& context, std::chrono::steady_clock::time_point now) {
    auto& state = registry();
    {
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(context.device);
        if (found == state.devices.end() || (found->second.buffers.empty() && found->second.memory.empty())) return;
    }
    const auto fenceStatus = context.Function<PFN_vkGetFenceStatus>("vkGetFenceStatus");
    const auto waitIdle = context.Function<PFN_vkQueueWaitIdle>("vkQueueWaitIdle");
    const auto take = [&](Deferred& deferred) {
        Deferred taken;
        taken.destroyBuffer = deferred.destroyBuffer;
        taken.freeMemory = deferred.freeMemory;
        taken.buffers.swap(deferred.buffers);
        taken.memory.swap(deferred.memory);
        destroyAll(context.device, taken);
    };
    {
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(context.device);
        if (found == state.devices.end()) return;
        auto& deferred = found->second;
        const auto objects = deferred.buffers.size() + deferred.memory.size();
        if (objects == 0) return;
        if (queuesIdle(context.device, fenceStatus, state)) {
            take(deferred);
            return;
        }
        if (objects < DrainObjects && now - deferred.oldest < DrainAge) return;
    }
    const auto idle = waitIdle(context.queue);
    if (idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST) throw std::runtime_error("AGC graphics: vkQueueWaitIdle before destroying deferred objects: Vulkan result " + std::to_string(idle));
    std::lock_guard lock(state.mutex);
    const auto found = state.devices.find(context.device);
    if (found != state.devices.end()) take(found->second);
}

void DestroyDeferredObjects(VkDevice device) noexcept {
    Deferred taken;
    {
        auto& state = registry();
        std::lock_guard lock(state.mutex);
        const auto found = state.devices.find(device);
        if (found == state.devices.end()) return;
        taken = std::move(found->second);
        state.devices.erase(found);
    }
    destroyAll(device, taken);
}

PFN_vkGetDeviceProcAddr TrackSubmissionsForDeferredDestruction() {
    return &submissionTrackingProc;
}

bool IsDeferredMemoryFree(PFN_vkFreeMemory freeMemory) {
    return freeMemory == &deferredFreeMemory;
}

std::size_t DeferredObjects(VkDevice device) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.devices.find(device);
    return found == state.devices.end() ? 0 : found->second.buffers.size() + found->second.memory.size();
}

}
