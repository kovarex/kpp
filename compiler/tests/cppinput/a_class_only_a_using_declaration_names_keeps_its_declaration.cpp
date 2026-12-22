// A class that the program only declares, and names in no type but in a using-declaration, keeps its declaration, which the
// using-declaration names; one that nothing names goes. (Found by Blender: BKE_volume_grid_fwd.hh's `using
// volume_grid::GVolumeGrid;`, whose class a build without OpenVDB does not define: "'volume_grid::GVolumeGrid' is not
// declared".)
namespace bke {
namespace volume_grid {
class GVolumeGrid;
class Unnamed;
template <class T> class VolumeGrid;
}  // namespace volume_grid
using volume_grid::GVolumeGrid;
using volume_grid::VolumeGrid;
}  // namespace bke

int main() { return 0; }
