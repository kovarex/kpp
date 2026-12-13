// A local variable never hides a namespace before `::`, where only namespaces and types are found
// ([basic.lookup.qual] 1): a file's namespace alias renamed after its file, because another file declares one of its
// name, is renamed there too, beside a local of its name, and the local keeps its own (Blender's MOD_nodes.cc:
// `bake::SimulationNodeCache *cache` after `NodesModifierBake &bake = ...`, with `namespace bake = bke::bake;`). So
// does a lambda's init-capture of its name, where it is declared and where it is used (Blender's
// view3d_gizmo_geometry_nodes.cc: `[eval_log = nmd_orig.runtime->eval_log]` beside `namespace eval_log =
// nodes::eval_log;`).
namespace lib {
namespace store {
namespace cache {
struct Entry {
  int size = 4;
};
}  // namespace cache
}  // namespace store

namespace bake = store::cache;

struct Bake {
  int frames = 3;
};

int run()
{
  int total = 0;
  for (int i = 0; i < 2; i++) {
    Bake bake;
    bake::Entry entry;
    total += bake.frames + entry.size;
  }
  bake::Entry last;
  return total + last.size;
}

int frames()
{
  return [bake = Bake{}]() { return bake.frames; }();
}
}  // namespace lib

int main()
{
  return lib::run() == 18 && lib::frames() == 3 ? 0 : 1;
}
