#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TIMESTAMPPOOLLIMIT_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_TIMESTAMPPOOLLIMIT_HPP

#include <cstdint>
#include <vulkan/vulkan.h>

namespace AgcDriver {

inline std::uint32_t TimestampPoolLimit(VkDriverId driver) {
    return driver == VK_DRIVER_ID_MOLTENVK ? 32u : 0u;
}

}

#endif
