#pragma once
// The syntax tree: every node kind, and a file's parse (ParsedFile). Nodes live in a per-file arena
// and are never freed individually.
#include "Node.hpp"
#include "Types.hpp"
#include "Declarations.hpp"
#include "Statements.hpp"
#include "Expressions.hpp"

struct Diagnostic
{
  uint32_t token;
  const char* message;
};

#include "ParsedFile.hpp"

// The library a file is of, as an audience names it (design.md 15): its name, "std" for the standard library's files (its
// clib/ ones too), empty for the program's.
inline std::string libraryOfFile(const ParsedFile* file) { return file->isLibrary ? std::string("std") : file->library; }

// What tells apart the entities two files declare private under one name (design.md 15), put
// before a qualified name (a symbol's, a type's in the IR): "<file name>@<its file's tag>::" for a
// private declaration (at the top level or in a namespace) and what is declared in it, else nothing. The tag is the one that
// names the file's lambdas (ParsedFile::lambdaTag: a hash of its name under its root, unique in the
// program), so the names are the same wherever the sources are (in the IR, the PDB, the modules'
// hashes); a file without one (the converter's parses) takes the hash of its path.
// A package's or a library's name (Decl::audience) puts "<package's path>@package::" (`src/entity@package::helper`) or
// "<library's name>@library::" ("program@library::" for the program's files) before it.
inline std::string filePrivatePrefix(const Decl* d)
{
  const Decl* top = d;
  while (top && !top->filePrivate && !top->audience && top->parent && !(top->file && top->parent == (const Decl*)top->file->libraryNamespace))
    top = top->parent;
  if (top && top->file && top->audience == AUDIENCE_Package)
    return top->file->package + "@package::";
  if (top && top->file && top->audience == AUDIENCE_Library)
    return (libraryOfFile(top->file).empty() ? std::string("program") : libraryOfFile(top->file)) + "@library::";
  if (!top || !top->filePrivate || !top->file)
    return std::string();
  const std::string& path = top->file->path;
  uint32_t hash = top->file->lambdaTag;
  if (hash == 0)
  {
    hash = 2166136261u;
    for (unsigned char c : path)
      hash = (hash ^ c) * 16777619u;
  }
  static const char digits[] = "0123456789abcdef";
  std::string tag = path.substr(path.find_last_of("/\\") + 1) + "@";
  for (int shift = 28; shift >= 0; shift -= 4)
    tag += digits[(hash >> shift) & 15];
  return tag + "::";
}

// A numbered class's or enumeration's number with its tag, as a name carries it (`f::Local@6c1f0e2a_3`, `Flag<int>/spec6c1f0e2a_7`;
// ClassDecl::number): the same wherever the declaration is written in its file, and unique in the program (the tag is the
// one that names the lambdas around it). One in a function's body is numbered in the function at file or class level it is
// in, under that function's tag (NumberInFunction, FunctionDecl::numberingTag); any other in its file, under the file's.
// A declaration the parser gave no number: its token.
inline std::string numberInFile(const Decl* d)
{
  uint32_t number = numberOf(d);
  if (number == UINT32_MAX)
    return std::to_string(d->token);
  uint32_t tag = d->file ? (d->file->lambdaTag ? d->file->lambdaTag : d->file->index) : 0;
  if (number & NumberInFunction)
  {
    number &= ~NumberInFunction;
    for (const Decl* p = d->parent; p; p = p->parent)
      if (p->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(p)->numberingTag)
      {
        tag = static_cast<const FunctionDecl*>(p)->numberingTag;
        break;
      }
  }
  static const char digits[] = "0123456789abcdef";
  std::string text;
  for (int shift = 28; shift >= 0; shift -= 4)
    text += digits[(tag >> shift) & 15];
  return text + "_" + std::to_string(number);
}
