// cppinput: the lines of a raw string literal are its text, whatever they start with: a `#` is no directive (a shader's
// `#version`, `#define`s and `#if`s), a `/*` opens no comment, and its empty lines stay. The passes over a file's lines
// read them as the C++ file's own: the lines that start with a `#`, and those of the branches of their `#if`s that C++'s
// macros do not take, and each empty line after two others were gone from the literal without a word, as was the code after
// a comment that opens behind one, up to the file's end; the file's own `#if`s after a `/*` in one were left in the kpp
// file; and a literal's last line in a list moved by a space with the lines aligned in it.
// found by Blender (92 of the literals in the shader tool's unit tests)
#include <cstdio>

#define LIGHTS 3

static const char *shader = R"(#version 330
#define LIGHTS 7
#if LIGHTS == 3
three LIGHTS
#else
other LIGHTS
#endif
  #  include "lights.glsl"
#include <math.glsl>
#ifdef GPU_METAL
metal
#endif
#pragma once
#undef LIGHTS
end)";

struct Source {
  const char *text = R"source(



#ifndef LIGHTS
"not )" its end




#endif
#define JOINED(a, b) \
  a##b // #if 0
/*
#error no error


)source";
};

// (the file's own directives after a literal are read as before, also after one with a `/*` that nothing closes)
#ifdef LIGHTS
static int lights() { return LIGHTS; }
#else
static int lights() { return 0; }
#endif

static int lines(const char *text)
{
  int found = 0;
  for (; *text; ++text)
    found += *text == '\n';
  return found;
}

static bool same(const char *a, const char *b)
{
  for (; *a && *a == *b; ++a)
    ++b;
  return *a == *b;
}

#define SAME(a, b) (same(a, b))

// (in macros' texts too: a constant's and a function's)
#define QUOTED R"(" no end, nor "here)"
#define COMMENTED R"(" /* no comment, and // none)"
#define REMARKED "a" /* a comment */ R"( "b" // none)" // another
#define FIRST_OF(a) same(a, R"x(it's /* "/*" )x")
static int after_them() { return FIRST_OF("it's /* \"/*\" ") ? lights() : 0; }

// (`static` is a letter shorter than kpp's `private`: the lines aligned in the list move with it)
static const char *listed[] = {"one", R"(two
2)", "three",
                               "four"};

int main()
{
  const char *inside = R"(
#if 0
zero
#endif
)" R"(#
#)"; /* a comment's
# line
#if 0
*/
  printf("%s|%s|%s\n", shader, Source().text, inside);
  if (!same(inside, "\n#if 0\nzero\n#endif\n#\n#"))
    return 1;
  if (lines(shader) != 14 || lines(Source().text) != 17)
    return 2;
  // (as a macro's argument)
  if (!SAME(R"(a /* b




#endif
c */)", "a /* b\n\n\n\n\n#endif\nc */"))
    return 3;
  if (!same(Source().text, "\n\n\n\n#ifndef LIGHTS\n\"not )\" its end\n\n\n\n\n#endif\n#define JOINED(a, b) \\\n  a##b // #if 0\n/*\n"
                           "#error no error\n\n\n"))
    return 4;
  if (!same(listed[1], "two\n2") || !same(listed[3], "four"))
    return 5;
  if (!same(QUOTED, "\" no end, nor \"here") || !same(COMMENTED, "\" /* no comment, and // none") || after_them() != 3)
    return 6;
  if (!same(REMARKED, "a \"b\" // none"))
    return 8;
  return lights() == 3 ? 0 : 7;
}
