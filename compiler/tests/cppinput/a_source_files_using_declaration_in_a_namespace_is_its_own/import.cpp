// A using-declaration in a namespace of a source file is that file's own, as C++ keeps it to its translation unit:
// `private`. Blender's grease_pencil_io_import_svg.cc says `namespace blender { using bke::greasepencil::Layer; ...`;
// until 2026-12-22 it was the program's, so that the Layer and the scale another file of the namespace finds through a
// using-directive (channels.cpp) were these: "Layer has no member 'strips'", and the wrong function without a word.
#include "layers.h"

namespace lib
{
using pencil::Frame;
using pencil::Layer;
using pencil::scale;

#include "import_table.h"

int imported()
{
  Layer layer;
  return scale(layer.frames()) + FRAMES[1].number;
}
}
