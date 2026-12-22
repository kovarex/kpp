#pragma once
namespace lib::gpu {
enum class Format { RGBA_8, RGBA_16, DEPTH_32 };
constexpr int SLOT_LAST = 5;
constexpr int SLOT_FIRST = 1;
inline int bytes(Format format) { return format == Format::RGBA_16 ? 8 : 4; }
}
#define RENDER_FORMAT RGBA_16
#define DEPTH_FORMAT lib::gpu::Format::DEPTH_32
