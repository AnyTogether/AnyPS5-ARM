# libSceAgcDriver

## change [Triangle strips through the barycentric tessellation stages]

- [Triangle strips through the barycentric tessellation stages](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Draw.cpp) (libSceAgcDriver) - without `geometryShader`, a triangle strip is expanded on the CPU into one three-point patch per triangle in Vulkan's strip order: (i, i+1, i+2), and for odd triangles (i, i+2, i+1), or (i+1, i, i+2) with `PROVOKING_VTX_LAST`. That is the order the geometry stage receives, so both routes give the same weights and per-vertex values; which order the console uses for odd triangles is not measured. A non-indexed strip ignores the primitive restart bit, which has no index to match; indexed strips with primitive restart throw. The records of an indirect strip are read on the CPU and drawn one by one, so a strip whose records the GPU has yet to write waits for them
