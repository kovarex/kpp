// cppinput: a macro's string literal that a `\` at a line's end continues on the next line is one text, as C++ takes such
// a `\` and the line end out before it reads tokens; so is a name or a number. The converter took them for a space, which
// they are between two tokens, and "one \" that goes on with "two" was "one  two" in the converted text, without a word.
// In a raw string literal both are its text, a `\` before the line end or none, and the literal's lines are written one
// after the other; so are they where a macro makes an argument's spelling a string.
// found by a C++ program written to compare what the conversion keeps of raw string literals
#define USAGE "convert \
FILE"
#define SHOWN(a) same(shown(a), "[\
" a "\
]")
#define LETTER '\
x'
#define NUMBER 12\
34
#define COUNTED(a) a##_\
count
#define SHADER R"(#version 330 \
void "main"()
{}
)"
#define ASKED(a) same(a, R"x(it's /* "a"
b)x")
#define SPELLED(a) #a
#define NONE \

#define LAST 7 \

static bool same(const char *a, const char *b)
{
  for (; *a && *a == *b; ++a)
    ++b;
  return *a == *b;
}

static const char *shown(const char *text) { return *text == 'a' ? "[a]" : "[]"; }

int main()
{
  if (!same(USAGE, "convert FILE") || sizeof(USAGE) != 13)
    return 1;
  if (!SHOWN("a") || !SHOWN(""))
    return 2;
  int one_count = 5;
  if (LETTER != 'x' || NUMBER != 1234 || COUNTED(one) != 5)
    return 3;
  if (!same(SHADER, "#version 330 \\\nvoid \"main\"()\n{}\n") || !ASKED("it's /* \"a\"\nb"))
    return 4;
  if (!same(SPELLED("o\
ne"), "\"one\"") || !same(SPELLED(R"(o
"ne)"), "R\"(o\n\"ne)\""))
    return 5;
  NONE return LAST - 7;
}
