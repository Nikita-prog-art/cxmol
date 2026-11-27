#pragma once

#include <std/sys/types.h>

// SPIR-V for mol/vk/shaders/*.vert|frag.
//
// The GLSL sources are the source of truth; build.py compiles them with
// `glslangValidator` and embeds the words in `$(B)/gen/vk_spv.cpp` through
// tools/embed_spv.py, so the library carries its shaders as bytes and needs no
// shader compiler or `.spv` file at run time. A host without glslangValidator
// still builds: the blob is empty (`*WordCount == 0`) and `VkRenderer::init()`
// fails with "no SPIR-V in this build" instead of the build breaking.
namespace cx::vk::spv {
    extern u32 const* const sceneVertex;
    extern u32 const sceneVertexWordCount;

    extern u32 const* const sceneFragment;
    extern u32 const sceneFragmentWordCount;
}
