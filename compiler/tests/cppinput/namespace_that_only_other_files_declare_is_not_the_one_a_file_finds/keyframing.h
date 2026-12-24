#pragma once

// cppinput: a namespace that C++'s translation unit finds further out than kpp, which sees every file's namespaces: the
// editors' own lib::ed::anim, which object.cpp never includes, hides lib::anim from lib::ed::object in kpp, as Blender's
// blender::ed::animrig hides blender::animrig (`animrig::autokeyframe_property`). object.cpp's `anim::key`, its
// function's `using namespace anim;` and `namespace keys = anim;` are lib::anim's, written so; lib::ed::anim declares a
// key of its own too, which kpp's lookup called silently. So is the `anim::key` of a macro's text where object.cpp uses
// the macro (Blender's EBONE_SELECTABLE, which stayed as written until 2026-12-22).
namespace lib {
namespace anim {
int key(int frame);
int insert(int frame);
}  // namespace anim
}  // namespace lib

#define KEYED_AFTER(frame, after) (anim::key(frame) + (after))
#define INSERT_AND_RETURN(frame) \
  do { \
    int inserted = anim::insert(frame); \
    return inserted + anim::key(inserted); \
  } while (0)
