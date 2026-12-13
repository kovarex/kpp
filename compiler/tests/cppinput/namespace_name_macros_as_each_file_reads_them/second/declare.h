#pragma once

// The other library's namespace macro, as gflags' gflags_declare.h has GFLAGS_NAMESPACE (`google`), unless its includer
// names another; and a macro whose body names it, as its DECLARE_int32's `::GFLAGS_NAMESPACE::int32`.
#ifndef FLAGS_NAMESPACE
#define FLAGS_NAMESPACE google_flags
#endif

#define FLAGS_COUNT() (::FLAGS_NAMESPACE::flagCount())

namespace FLAGS_NAMESPACE
{
int flagCount();
}
