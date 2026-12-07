// The profiler's macros: Tracy's zones where the build has Tracy, nothing where it has not (Blender's PRF_profile.hh),
// and a debug build's nothing for the variables only its asserts read (BLI_utildefines.hh).
#pragma once
#include <cstdint>

namespace blender {
enum class ProfileCategory : uint32_t { Default = 0x666666, Draw = 0x00C49F };

#ifdef WITH_TRACY
#  define PRF_scope(category) ZoneScopedC(uint32_t(category))
#  define PRF_scope_with_name(ui_name, category) ZoneScopedNC(ui_name, uint32_t(category))
#else
#  define PRF_scope(category)
#  define PRF_scope_with_name(ui_name, category)
#endif
}  // namespace blender

#ifndef NDEBUG
#  define UNUSED_VARS_NDEBUG(...)
#else
#  define UNUSED_VARS_NDEBUG(...) ((void)(__VA_ARGS__))
#endif
