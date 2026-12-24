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

// The name of the class or the static data member that an explicit instantiation instantiates, or null (a function's).
inline const QualifiedName* instantiatedName(const ExplicitInstantiationDecl* d)
{
  if (d->variable)
    return &static_cast<const NameExpr*>(d->variable)->name;
  return d->type ? &static_cast<const NamedType*>(d->type)->name : nullptr;
}

// The library a file is of, as an audience names it (design.md 15): its name, "std" for the standard library's files (its
// clib/ ones too), empty for the program's.
inline std::string libraryOfFile(const ParsedFile* file) { return file->isLibrary ? std::string("std") : file->library; }

// How d, a namespace's declaration, writes its audience (design.md 15): `private`, `private(package)`,
// `private(Inserter::update, Belt)`; empty where it writes none.
inline std::string audienceWritten(const Decl* d)
{
  if (d->kind == NodeKind::EnumeratorDecl && d->parent)
    d = d->parent; // (an unscoped enumeration's enumerators are its namespace's names as it is)
  if (d->filePrivate)
    return "private";
  switch (d->audience)
  {
    case AUDIENCE_Package: return "private(package)";
    case AUDIENCE_Library: return "private(library)";
    case AUDIENCE_List: return "private(" + d->file->audienceLists[d->audienceList - 1].written() + ")";
    default: return std::string();
  }
}

// What tells apart the entities two files declare private under one name (design.md 15), put
// before a qualified name (a symbol's, a type's in the IR): "<file name>@<its file's tag>::" for a
// private declaration (at the top level or in a namespace) and what is declared in it, else nothing. The tag is the one that
// names the file's lambdas (ParsedFile::lambdaTag: a hash of its name under its root, unique in the
// program), so the names are the same wherever the sources are (in the IR, the PDB, the modules'
// hashes); a file without one (the converter's parses) takes the hash of its path.
// A package's or a library's name (Decl::audience) puts "<package's path>@package::" (`src/entity@package::helper`) or
// "<library's name>@library::" ("program@library::" for the program's files) before it, and one private to a list of
// functions and classes its file's tag with a hash of the list (`Crane.kpp@ec3386b1_5d0c2f71::limit`): two lists of one file
// may each have a function of one name and parameters.
inline std::string filePrivatePrefix(const Decl* d)
{
  const Decl* top = d;
  while (top && !top->filePrivate && !top->audience && top->parent && !(top->file && top->parent == (const Decl*)top->file->libraryNamespace))
    top = top->parent;
  if (top && top->file && top->audience == AUDIENCE_Package)
    return top->file->package + "@package::";
  if (top && top->file && top->audience == AUDIENCE_Library)
    return (libraryOfFile(top->file).empty() ? std::string("program") : libraryOfFile(top->file)) + "@library::";
  const bool ofList = top && top->file && top->audience == AUDIENCE_List && top->audienceList;
  if (!top || !top->file || (!top->filePrivate && !ofList))
    return std::string();
  auto hashOf = [](const std::string& text)
  {
    uint32_t hash = 2166136261u;
    for (unsigned char c : text)
      hash = (hash ^ c) * 16777619u;
    return hash;
  };
  const std::string& path = top->file->path;
  std::string tag = path.substr(path.find_last_of("/\\") + 1) + "@";
  auto add = [&](uint32_t hash)
  {
    for (int shift = 28; shift >= 0; shift -= 4)
      tag += "0123456789abcdef"[(hash >> shift) & 15];
  };
  add(top->file->lambdaTag ? top->file->lambdaTag : hashOf(path));
  if (ofList)
  {
    tag += '_';
    add(hashOf(top->file->audienceLists[top->audienceList - 1].key));
  }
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
  if ((number & NumberInFunction) || d->kind == NodeKind::VariableDecl) // (a static local's: VariableDecl::number)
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
