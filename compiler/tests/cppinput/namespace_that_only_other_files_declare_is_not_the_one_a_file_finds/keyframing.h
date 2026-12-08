#pragma once

// cppinput: a namespace that C++'s translation unit finds further out than kpp, which sees every file's namespaces: the
// editors' own lib::ed::anim, which object.cpp never includes, hides lib::anim from lib::ed::object in kpp, as Blender's
// blender::ed::animrig hides blender::animrig (`animrig::autokeyframe_property`). object.cpp's `anim::key`, its
// function's `using namespace anim;` and `namespace keys = anim;` are lib::anim's, written so; lib::ed::anim declares a
// key of its own too, which kpp's lookup called silently.
namespace lib {
namespace anim {
int key(int frame);
int insert(int frame);
}  // namespace anim
}  // namespace lib
