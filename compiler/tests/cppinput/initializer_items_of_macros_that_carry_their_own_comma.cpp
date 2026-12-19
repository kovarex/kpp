// cppinput: object-like macros of an initializer's items that carry their own comma, used one after another and
// before the last item with no comma between (Blender's rna_space.cc: `#define V3D_S3D_CAMERA_LEFT {STEREO_LEFT_ID,
// "LEFT", ICON_RESTRICT_RENDER_OFF, "Left", ""},` and two more, in `{ V3D_S3D_CAMERA_LEFT V3D_S3D_CAMERA_RIGHT
// V3D_S3D_CAMERA_S3D{0, nullptr, 0, nullptr, nullptr}, }`), are written out where C++ reads them as items: the parse lost
// the initializer at the second one, and with it the namespace around it, whose `}` was "unexpected" at its end, and the
// declarations after the initializer were no longer read in it (a static function was not written private).
struct Item {
  int id;
  const char *name;
};

#define ITEM_LEFT {1, "left"},
#define ITEM_RIGHT {2, "right"},
#define ITEM_BOTH {3, "both"},

namespace space {

static const Item items[] = {
    ITEM_LEFT ITEM_RIGHT ITEM_BOTH{0, nullptr},
};

static const Item views[] = {ITEM_BOTH ITEM_LEFT};

static int after() { return 5; }

}  // namespace space

int main()
{
  return space::items[2].id == 3 && space::items[3].id == 0 && sizeof(space::items) / sizeof(Item) == 4 &&
                 space::views[1].id == 1 && space::after() == 5 ?
             0 :
             1;
}
