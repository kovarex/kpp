#pragma once

// A header that names FLAGS_NAMESPACE without defining it: its includer has included declare.h before it.
namespace FLAGS_NAMESPACE
{
inline int twice(int value) { return 2 * value; }
}
