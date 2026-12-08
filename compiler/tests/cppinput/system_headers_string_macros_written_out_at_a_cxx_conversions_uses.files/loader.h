#pragma once

// A loader of the fake library's functions, as Blender's volk.h is of Vulkan's: its platform's header only where an
// includer asks for it first (GHOST_ContextVK.cc's VK_USE_PLATFORM_XLIB_KHR), which the converter does not, as it
// converts this header once, preprocessed alone.
#ifdef FAKE_USE_PLATFORM_SURFACE
#  include <fakelib/fake_surface.h>
#endif

inline int loader_ready() { return 1; }
