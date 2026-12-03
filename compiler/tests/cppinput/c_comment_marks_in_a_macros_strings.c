/* A `//` or the opening of a block comment inside a string literal of a #define is the literal's, no comment: SDL's
   shader sources write `"uniform vec4 texel_size; // texel size\n" \` among a macro's lines, and the lexer took the rest
   of that line for a comment, so that the macro's next line was code ("expected declaration"), and the converter cut
   the macro's body there, writing its uses out as `"uniform vec4 texel_size; ` before the source's next literal. A
   line comment goes on past a backslash at its end, as C splices the lines before it reads comments. */
#include <string.h>

#define PROLOGUE                                   \
"uniform vec4 texel_size; // texel size\n"         \
"\n"
#define URL "http://example.com/a/*b*/" // the address
#define QUOTE '\'' // a quote
#define TWO 2 // goes on \
    past its line end

static const char *source = PROLOGUE "void main() {}\n";

int main(void)
{
  if (strcmp(source, "uniform vec4 texel_size; // texel size\n\nvoid main() {}\n") != 0)
    return 1;
  if (strcmp(&URL[20], "/*b*/") != 0)
    return 2;
  return QUOTE + TWO - 41;
}
