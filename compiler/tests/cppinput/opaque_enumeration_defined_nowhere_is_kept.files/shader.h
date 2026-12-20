#pragma once

namespace rt
{
enum class ERayTracingPayloadType : unsigned int;

struct Shader
{
	ERayTracingPayloadType payload;
	static ERayTracingPayloadType pick(unsigned v) { return static_cast<ERayTracingPayloadType>(v); }
};
} // namespace rt
