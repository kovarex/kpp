// cppinput: a static function declared in an `extern "C" {` block and defined after it, as stb_truetype.h's are in
// imgui_draw.cpp (STBTT_DEF, which is `static` under STBTT_STATIC): its definition has C linkage too, without being
// in the block. It is the file's own (private), its prototype goes as every prototype does, and the block closes
// where it did. The same with a `static` that a macro writes.
#define OWN_DEF static

extern "C" {
typedef struct thing
{
  int w;
} thing;

static int twice(thing* t);
OWN_DEF int thrice(thing* t);
}

static int twice(thing* t) { return t->w * 2; }
OWN_DEF int thrice(thing* t) { return t->w * 3; }

int main()
{
  thing t;
  t.w = 3;
  return twice(&t) + thrice(&t) == 15 ? 0 : 1;
}
