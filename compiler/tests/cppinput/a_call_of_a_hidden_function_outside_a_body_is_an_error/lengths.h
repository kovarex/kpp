#pragma once
template <class T> int lengthOf(const T& value) { return value.size; }
struct Text { int size; };
inline int depthOf(const Text& text) { return text.size + 1; }
