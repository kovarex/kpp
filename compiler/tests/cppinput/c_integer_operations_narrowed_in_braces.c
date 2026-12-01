/* Integer operations narrowed in braces: SDL_hidapi_gip.c's `Uint8 buffer[] = { ..., header->flags & GIP_FLAG_SYSTEM,
   ..., fragment_offset >> 24, ..., bytes_remaining >> 8 }`, of `#define GIP_FLAG_SYSTEM (1u << 5)`, a Uint32 offset
   and a Uint16 count. C gives an operator's value the type of its promoted operands, an unsigned int, a Uint32 and an
   int here, and converts it to the element's as an assignment would; kpp's brace initialization, as C++'s, refuses
   the narrowing of a value that is not a constant, so the conversion writes the conversion C makes,
   `(Uint8)(fragment_offset >> 24)`. An operation whose operand's type the conversion does not know is an int at least,
   which a byte narrows too; an int's difference narrows to an unsigned int. A constant that fits, a comparison (a bool
   in kpp) and an unsigned product for an unsigned int are left as they are. */
#include <stdint.h>

typedef uint8_t Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;

#define FLAG_SYSTEM (1u << 5)
#define FLAG_LOW 1

enum mode
{
  MODE_READ = 2,
  MODE_WRITE = 4
};

typedef struct
{
  Uint8 type;
  Uint8 flags;
} Header;

static int acknowledge(const Header *header, Uint32 offset, Uint16 remaining)
{
  Uint8 buffer[] = {
    header->type,
    header->flags & FLAG_SYSTEM,
    (Uint8) offset,
    offset >> 24,
    (Uint8) remaining,
    remaining >> 8,
    (1 << 3) | FLAG_LOW,
    MODE_WRITE | header->flags,
    header->type > header->flags,
  };
  int total = 0;
  for (unsigned i = 0; i < sizeof(buffer); ++i)
    total = total * 3 + buffer[i];
  return total;
}

static Uint32 difference(int a, int b, unsigned count)
{
  Uint32 words[] = { a - b, count * 2u };
  return words[0] + words[1];
}

int main(void)
{
  Header header = {7, 0x21};
  int expected = 0;
  int values[] = {7, 0x20, 3, 5, 1, 2, 9, 0x25, 0};
  for (unsigned i = 0; i < 9; ++i)
    expected = expected * 3 + values[i];
  if (acknowledge(&header, 0x05000003u, 0x0201) != expected)
    return 1;
  if (difference(2, 5, 4) != 5u)
    return 2;
  return 0;
}
