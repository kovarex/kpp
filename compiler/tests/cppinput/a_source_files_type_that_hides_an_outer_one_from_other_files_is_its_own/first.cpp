// cppinput: a type that a source file declares in a namespace is found by the code of its translation unit alone in C++, and
// kpp's hid the global one of its name from every other file of that namespace, silently where the code fits both: it is the
// file's own, written private. (Blender's itasc_plugin.cc has `enum IK_SegmentAxis` in namespace blender, as IK_solver.h has
// at global scope: iksolver_plugin.cc's `IK_SetLimit(seg, IK_X, ...)`, in that namespace too, took the first one's IK_X.)
// Not one that another file means, `struct Handle *` where no Handle is declared, nor one whose name nothing around it has.
namespace app
{
enum Axis { AxisX = 5, AxisY = 6 };
struct Limits { int most = 70; };
struct Handle { int number = 4; };
struct Unlike { int size = 1; };
Handle made;
struct Handle *handle() { return &made; }
int numberOf(struct Handle *handle) { return handle->number; }
int first() { return AxisX * 1000 + AxisY * 100 + Limits().most + Unlike().size; }
}
