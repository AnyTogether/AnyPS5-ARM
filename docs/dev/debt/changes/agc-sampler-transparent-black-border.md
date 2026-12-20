# libSceAgcDriver

## add Functional

- [Sampler table entries that clamp to a border](../../../core/libs/prx/libSceAgcDriver/Graphics/src/ShaderResources.cpp) - an entry selected at run time from a sampler table is paired with its texture only by the shader, so the numeric class of the texture it samples (float or integer) is not known when its Vulkan sampler is made. A transparent-black border is accepted, because its float and integer forms are both all zeros and every channel swizzle keeps them zero; an opaque black, opaque white or border-color-table border throws, which rejects the draw.
