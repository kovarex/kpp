#pragma once
// (Cycles' util/defines.h: address space qualifiers, nothing on the CPU)
#define ccl_private
#define ccl_global
// (Vulkan Memory Allocator's annotations, nothing unless the build asks for them)
#ifndef VMA_LEN_IF_NOT_NULL
#define VMA_LEN_IF_NOT_NULL(len)
#endif
#ifndef VMA_EXTENDS_VK_STRUCT
#define VMA_EXTENDS_VK_STRUCT(s)
#endif

struct Info
{
  int count = 0;
  const void *VMA_EXTENDS_VK_STRUCT(Info) next = nullptr;
};

int total(const int *VMA_LEN_IF_NOT_NULL(count) values, int count, const ccl_global Info *info);
