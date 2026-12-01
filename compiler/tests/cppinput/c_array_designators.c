/* C's array designators, `[N] = value` (SDL_shaders_gpu.c's shader tables, `[VERT_SHADER_LINEPOINT] = {...}`): kpp's
   braces give an array its elements in order, so a designator whose index is its element's place goes, the index an
   integer written as one or an enumerator whose value the enumeration's literals give (or an enumerator of its own before
   it). A value is one element where it has braces of its own (a struct's), or where the elements are scalars (integers,
   pointers), also in an element's braces of an array of arrays. The parse read the `[` as a lambda's ("expected lambda
   body"). */
typedef enum
{
  SHADER_INVALID = -1,
  SHADER_LINE,
  SHADER_COLOR,
  SHADER_TEXTURE,
  SHADER_LAST = SHADER_TEXTURE,
  SHADER_COUNT
} ShaderID;

typedef struct
{
  int samplers;
  int buffers;
} Sources;

static const Sources sources[SHADER_COUNT] = {
  [SHADER_LINE] = { .samplers = 0, .buffers = 1 },
  [SHADER_COLOR] = { .samplers = 1, .buffers = 1 },
  [SHADER_LAST] = { .samplers = 2, .buffers = 0 },
};

static const char* const names[SHADER_COUNT] = { [SHADER_LINE] = "line", "color", [SHADER_TEXTURE] = "texture" };
static const int squares[4] = { [0] = 0, 1, [0x2] = 4, 9 };
static const int grid[2][2] = { [0] = { 1, 2 }, [1] = { [0] = 3, 4 } };

int main(void)
{
  int ok = sources[SHADER_TEXTURE].samplers == 2 && sources[SHADER_LINE].buffers == 1 && squares[3] == 9;
  return ok && names[SHADER_COLOR][0] == 'c' && grid[1][1] == 4 ? 0 : 1;
}
