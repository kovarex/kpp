#pragma once

/* A library's namespace macros, as nlohmann's json.hpp has them: an inline namespace whose name macros paste
 * together from its ABI tags, empty unless the build asks for them, and its version. */
#ifndef LIB_DIAGNOSTICS
#define LIB_DIAGNOSTICS 0
#endif

#if LIB_DIAGNOSTICS
#define LIB_ABI_TAG_DIAGNOSTICS _diag
#else
#define LIB_ABI_TAG_DIAGNOSTICS
#endif
#define LIB_ABI_TAG_LEGACY

#define LIB_VERSION_MAJOR 3
#define LIB_VERSION_MINOR 11

#define LIB_ABI_TAGS_CONCAT_EX(a, b) lib_abi ## a ## b
#define LIB_ABI_TAGS_CONCAT(a, b) \
    LIB_ABI_TAGS_CONCAT_EX(a, b)

#define LIB_VERSION_CONCAT_EX(major, minor) \
    _v ## major ## _ ## minor
#define LIB_VERSION_CONCAT(major, minor) \
    LIB_VERSION_CONCAT_EX(major, minor)

#define LIB_NAMESPACE_CONCAT_EX(a, b) a ## b
#define LIB_NAMESPACE_CONCAT(a, b) \
    LIB_NAMESPACE_CONCAT_EX(a, b)

#ifndef LIB_NAMESPACE_BEGIN
#define LIB_NAMESPACE_BEGIN                                                    \
    namespace lib                                                              \
    {                                                                          \
    inline namespace LIB_NAMESPACE_CONCAT(                                     \
                LIB_ABI_TAGS_CONCAT(LIB_ABI_TAG_DIAGNOSTICS, LIB_ABI_TAG_LEGACY), \
                LIB_VERSION_CONCAT(LIB_VERSION_MAJOR, LIB_VERSION_MINOR))      \
    {
#endif

#ifndef LIB_NAMESPACE_END
#define LIB_NAMESPACE_END                               \
    }  /* namespace (inline namespace) NOLINT */ \
    }  // namespace lib
#endif

LIB_NAMESPACE_BEGIN
namespace detail
{

template<typename T> T twice(T value)
{
    return value * 2;
}

}  // namespace detail
LIB_NAMESPACE_END


LIB_NAMESPACE_BEGIN

struct Counter
{
    int value = 0;
    int doubled() const
    {
        return detail::twice(value);
    }
};

int counted(const Counter& counter);

LIB_NAMESPACE_END
