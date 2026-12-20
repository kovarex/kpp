#pragma once

// glog's role: a using-declaration at file scope, for every file that includes the header
namespace fmtlib {
inline int width(int value) { return value + 100; }
}  // namespace fmtlib

using fmtlib::width;

inline int widest() { return width(5); }
