/* Names of string macros side by side are pieces of one string, as C pastes the literals they expand to: SDL's
   shader sources write `PALETTE_SHADER_PROLOGUE PALETTE_SHADER_FUNCTIONS "\n" ...` and
   `YUV_SHADER_PROLOGUE NV12_RA_SHADER_BODY;`, which the parse read as a name and a second one after it ("expected ';'
   after declaration"). */
#include <string.h>

#define PROLOGUE "varying vec4 v_color;\n"
#define FUNCTIONS "vec4 sample(vec2 uv);\n"
#define BODY "void main() {}\n"

static const char solid[] = PROLOGUE FUNCTIONS "\n" BODY;
static const char plain[] = PROLOGUE BODY;
static const struct
{
  const char *vertex;
  const char *fragment;
} sources[] = {
  {PROLOGUE, PROLOGUE FUNCTIONS BODY},
  {BODY, FUNCTIONS PROLOGUE},
};

static size_t length(const char *text)
{
  return strlen(text);
}

int main(void)
{
  if (strcmp(solid, "varying vec4 v_color;\nvec4 sample(vec2 uv);\n\nvoid main() {}\n") != 0)
    return 1;
  if (sizeof(plain) != 38 || length(plain) != 37 || length(PROLOGUE BODY) != 37)
    return 2;
  if (strcmp(sources[1].fragment, FUNCTIONS PROLOGUE) != 0 || strlen(sources[0].fragment) != 59)
    return 3;
  return 0;
}
