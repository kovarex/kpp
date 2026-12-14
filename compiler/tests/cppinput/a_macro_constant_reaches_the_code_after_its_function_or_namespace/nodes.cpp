// A source file's macro constants defined among a function's statements, in a namespace (Blender's
// node_shader_bsdf_principled.cc: `#define SOCK_BASE_COLOR_ID 0` and the other sockets' indexes among node_declare's
// statements, in namespace blender::nodes::node_shader_bsdf_principled_cc, which its node_shader_gpu names): the rest of
// the file's, one that only its function names that function's.
namespace blender::nodes::bsdf_cc {

static int declare(int *sockets)
{
  sockets[0] = 3;
#define SOCK_BASE_COLOR_ID 0
  sockets[1] = 5;
#define SOCK_METALLIC_ID 1
  int unused_sockets = 2;
#define SOCK_COUNT_HERE 7
  return unused_sockets + SOCK_COUNT_HERE;
}

static int gpu(const int *in)
{
  return in[SOCK_BASE_COLOR_ID] + in[SOCK_METALLIC_ID];
}

}  // namespace blender::nodes::bsdf_cc

int node_total()
{
  int sockets[2] = {};
  int declared = blender::nodes::bsdf_cc::declare(sockets);
  return declared + blender::nodes::bsdf_cc::gpu(sockets) + SOCK_METALLIC_ID;
}
