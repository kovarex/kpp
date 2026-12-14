// cppinput: a function-like macro whose text pastes a name is written out at each of its uses, where it names a type
// too, as the preprocessor writes it there, a system header's too: glog's symbolize.cc declares
// `GetSectionHeaderByType(const int fd, ElfW(Half) sh_num, const off_t sh_offset, ElfW(Word) type, ElfW(Shdr) *out)`
// and `ElfW(Ehdr) elf_header;` with link.h's `#define ElfW(type) _ElfW (Elf, __ELF_NATIVE_CLASS, type)`, which pastes
// Elf64_Half through two more macros. Until 2026-12-14 the conversion wrote out only the program's own such macros, and
// those only before a `(` (a function that the macro names, or a call): its parse lost at the parameters, "expected ')'
// after parameters", and the uses stayed calls of a macro that kpp has not. A use of the program's own macro that names
// a function as a value (`HANDLER(click)`) is written out too.
#include <cstdio>
#include <fakelib/fakelink.h>

#include "words.h"

struct Table
{
  WordW(Half) count;
  WordW(Shdr) headers[3];
};

static WordW(Word) find_header(const Table &table, WordW(Half) count, WordW(Word) type, WordW(Shdr) *out)
{
  for (WordW(Half) i = 0; i < count && i < table.count; i++)
    if (table.headers[i].type == type)
    {
      *out = table.headers[i];
      return i;
    }
  return 99;
}

static int on_click(int x) { return x * 2; }

int main()
{
  Table table = {3, {{1, 10}, {7, 20}, {9, 30}}};
  WordW(Shdr) header = {0, 0};
  WordW(Word) at = find_header(table, 3, 7, &header);
  int (*handler)(int) = HANDLER(click);
  printf("%u %u %u %d %d\n", unsigned(at), unsigned(header.size), unsigned(sizeof(WordW(Half))), handler(21),
         int(find_header(table, 2, 9, &header)));
  return at == 1 && header.size == 20 && handler(21) == 42 ? 0 : 1;
}
