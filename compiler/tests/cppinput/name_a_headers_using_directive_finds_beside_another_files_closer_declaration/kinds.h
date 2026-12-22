#pragma once
// A function of app that no file reading ast.h declares (a header's: a source file's own would be private to it in kpp)
namespace app {
inline int kind() { return 2; }
}  // namespace app
