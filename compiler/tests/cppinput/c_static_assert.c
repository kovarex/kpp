/* C11's _Static_assert, which SDL's headers write through SDL_COMPILE_TIME_ASSERT: kpp spells it static_assert, as
   C23 and C++ do, so the conversion writes it so, at file scope, in a block and in a macro's body. */
#define COMPILE_TIME_ASSERT(name, x) _Static_assert(x, #x)

typedef struct
{
  int format;
  int channels;
  int freq;
} audio_spec;

_Static_assert(sizeof(int) == 4, "int has 4 bytes");
COMPILE_TIME_ASSERT(spec_size, sizeof(audio_spec) == 12);

int main(void)
{
  _Static_assert(sizeof(audio_spec) == 3 * sizeof(int), "three ints");
  COMPILE_TIME_ASSERT(int_size, sizeof(int) == 4);
  return 0;
}
