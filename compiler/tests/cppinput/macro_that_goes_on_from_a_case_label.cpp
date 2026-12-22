// A macro whose text goes on from the `case` before its use, the label's value and more labels (Blender's shader tool,
// `#define EXPRESSION_TOKENS Ampersand: case BitwiseNot: case Colon`, used as `case EXPRESSION_TOKENS:`): written out at
// the use, one label listing their values, as the switch's own labels side by side are. Until 2026-12-22 the macro was
// left with a TODO, its name not declared; and a function-like macro's labels stood side by side, of which kpp's first
// ones run nothing, silently.
#include "macro_that_goes_on_from_a_case_label.h"

enum TokenType { Word, Number, Ampersand, BitwiseNot, Colon, Semicolon, ParOpen };

#define EXPRESSION_TOKENS \
  Ampersand: \
  case BitwiseNot: \
  case Colon

// (a function-like one's first value is its argument)
#define NAMES(first) first: case Number

// The macro's labels alone, and a default.
static int precedence(TokenType type)
{
  switch (type) {
    case EXPRESSION_TOKENS:
      return 2;
    case Semicolon: /* Ends the expression. */
      return 1;
    default:
      return 0;
  }
}

// Labels beside the macro's, before and after it.
static bool endsStatement(TokenType type)
{
  bool ends = false;
  switch (type) {
    case ParOpen:
    case EXPRESSION_TOKENS:
    case Word:
      break;
    case Number:
    case Semicolon:
      ends = true;
      break;
  }
  return ends;
}

// A function-like macro's.
static int kind(TokenType type)
{
  switch (type) {
    case NAMES(Word):
      return 5;
    default:
      return 6;
  }
}

// A header's macro.
static bool isObjectData(IdType type)
{
  switch (type) {
    case OBJECT_DATA_CASE: {
      return true;
    }
    default:
      return false;
  }
}

int main()
{
  if (precedence(Ampersand) != 2 || precedence(BitwiseNot) != 2 || precedence(Colon) != 2 || precedence(Semicolon) != 1 ||
      precedence(Word) != 0)
    return 1;
  if (endsStatement(ParOpen) || endsStatement(Ampersand) || endsStatement(Colon) || endsStatement(Word) || !endsStatement(Number) ||
      !endsStatement(Semicolon))
    return 2;
  if (kind(Word) != 5 || kind(Number) != 5 || kind(ParOpen) != 6)
    return 3;
  if (!isObjectData(ID_MESH) || !isObjectData(ID_CURVE) || !isObjectData(ID_LAMP) || isObjectData(ID_SCENE) || isObjectData(ID_IMAGE))
    return 4;
  return 0;
}
