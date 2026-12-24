#pragma once

// The types that a pasted name names, as elf.h's Elf64_Half, Elf64_Word and Elf64_Shdr.
typedef unsigned short Word64_Half;
typedef unsigned int Word64_Word;
struct Word64_Shdr
{
  Word64_Word type;
  Word64_Half size;
};

// A function that a macro's call names, by a name that it pastes.
#define HANDLER(name) on_##name
