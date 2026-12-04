# libSceAgcDriver

## add Functional

- [Native f16 on Apple GPUs](../../../core/libs/prx/libSceAgcDriver/Execution/src/VulkanDevice.cpp) (libSceAgcDriver, macOS): MoltenVK reports no f16 denormal preserve mode, but the driver uses native f16 arithmetic and conversions on Apple GPUs. On an M5 Pro, Metal's `half` add, subtract, multiply, `fma` and conversions returned the correctly rounded result, denormals included, over about 16 million random inputs each. Other Apple GPUs are not measured.
