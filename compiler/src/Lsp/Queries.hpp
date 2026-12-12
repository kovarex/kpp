#pragma once
// Part of kpp --lsp: lsp.cpp includes it where it was, after Server, whose queries of the kept program these answer by
// name (docs/code-queries.md): what `kpp query` and `kpp --mcp` give an agent. An answer is text: one line per item,
// each place path:line, paths from the project's folder (the standard library's as they are).

// A tool and its parameters: the one list kpp query's command line, kpp --mcp's tool list and the checks of a request
// read. A positional parameter is the word after the tool's name on the command line.
struct QueryParameter
{
  const char* name;
  // string, integer, boolean; strings: one value or several, each answered in turn (kpp --mcp's array, of which one
  // string is taken as one value; the command line's words)
  const char* type;
  const char* description;
  bool positional = false;
  bool required = false;
  const char* values = nullptr; // a string's allowed values, comma-separated (null: any)
  // a request's other names for it, comma-separated: of one value alone (name, query, path), and those agents guess before
  // they read the schema (file, files; names for find's texts)
  const char* alias = nullptr;
};

struct QueryTool
{
  const char* name;
  const char* description;
  std::vector<QueryParameter> parameters;
  bool writes = false; // it changes files (rename): no read-only tool for kpp --mcp
};

// The tools, each that writes no file with the two parameters that cut a long answer: maxChars, after which the answer
// ends with `next: CURSOR`, and cursor, with which the same query goes on from there. A cursor is a line of the answer,
// which is in one order however often it is asked, with a mark of that line's text, by which it is found again where an
// edit in between moved it: nothing is kept between the two queries.
std::vector<QueryTool> withAnswerCut(std::vector<QueryTool> tools)
{
  for (QueryTool& t : tools)
    if (!t.writes)
    {
      t.parameters.push_back({"maxChars", "integer", "At most about this many characters of the answer, cut at a line's end; the answer then ends with "
                                                     "`next: CURSOR` (default: all of it; kpp --mcp: 20000)"});
      t.parameters.push_back({"cursor", "string", "The CURSOR a cut answer ended with: the same query, with it, gives what follows"});
    }
  return tools;
}

const std::vector<QueryTool>& queryTools()
{
  static const char* name = "A declaration's name as code writes it: Inserter, Inserter::update, shapes::Box::area (the tail of a qualified name "
                            "is enough); NAME:LINE, of several declarations so named, the one whose name is on that line, else whose text holds it; "
                            "a place, FILE.kpp:LINE (a path, or its end when one file's is that): the innermost declaration holding the line";
  static const char* names = "Declarations' names as code writes them, one or several, each answered in turn: Inserter, Inserter::update, "
                             "shapes::Box::area (the tail of a qualified name is enough), an operator function's too (Box::operator==, "
                             "operator[], Box::operator new, Box::operator bool); NAME:LINE, of several declarations so named, the "
                             "one whose name is on that line, else whose text holds it (a use's line: the function it is in); a place, "
                             "FILE.kpp:LINE (a path, or its end when one file's is that: Box.kpp:12), the innermost declaration holding "
                             "the line (members, layout: its class)";
  static const char* line = "Of several declarations so named, the one whose name is on this line (as find or declaration gives it), for each "
                            "name without a :LINE of its own";
  static const std::vector<QueryTool> tools = withAnswerCut({
    {"find",
     "To find a declaration from a part of its name, before a text search or a search of files. "
     "Declarations whose names match a text: exact names first, then names starting with it and names holding it (names holding its "
     "letters in order, each at a word's start or later in the word of the one before, only when none holds it: boxgr is BoxGrows), the program's "
     "and its libraries' before imported C's. Under their files, each with its line, kind and qualified name. A text with :: looks in the scopes "
     "so named (Box::ar), and Box:: lists Box's names. rev: the declarations the files of a revision write, another branch's without a "
     "checkout.",
     {{"texts", "strings", "The texts names match, one or several, each answered in turn", true, true, nullptr,
       "query,text,name,names"},
      {"limit", "integer", "At most this many lines of each (default 50)"},
      {"rev", "string", "A revision (a commit, a branch, a tag): answered from the files as they are there, read through git and parsed, "
                        "nothing resolved"}}},
    {"declaration",
     "What a name is, in a line or two: ask it before body when the signature or the type is enough. "
     "Each declaration of a name as written (a function's signature, a type alias's type, a variable's type and initializer), with its "
     "kind, qualified name, place and comment (several under their files), and a function's definition's place when that is elsewhere.",
     {{"names", "strings", names, true, true, nullptr, "name"}, {"line", "integer", line}}},
    {"members",
     "A class's fields and methods without reading its file. "
     "A class's, struct's or enum's members: its types, its data members with their initializers and its member functions, each with its "
     "line, its access (in a class), its declaration and the first line of its comment, then its friend classes. inherited: its bases' "
     "public and protected members too, base by base, an overridden one listed once. A class of more members than a few thousand "
     "characters list is answered by their number of each kind, unless what or filter says which. A template's are its primary "
     "template's, with its specializations' places (Atomic<SharedPtr<T>>, as written, gives one's); an alias's are its target's, "
     "which the answer names first. rev: the members its file declares at a revision, no inherited ones.",
     {{"names", "strings", names, true, true, nullptr, "name"},
      {"what", "string", "fields, methods or types alone, or all however many (default: all, counted when they are many)", false, false,
       "all,fields,methods,types"},
      {"inherited", "boolean", "The bases' members too"},
      {"filter", "string", "Only the members whose names hold this text (any case)"},
      {"rev", "string", "A revision (a commit, a branch, a tag): answered from the files as they are there, read through git and parsed, "
                        "nothing resolved"}}},
    {"references",
     "Where a name is used, instead of a text search, which also finds comments, strings and other names so spelled. "
     "Every use of a declaration as the compiler resolved it: by file, each use with its line, the function it is in "
     "(whose code body gives) and the line's text; a variable's, data member's or parameter's each marked read or write (write: it can "
     "change the value: assigned, ++, a non-const method called on it, passed by non-const reference or address). A virtual function's "
     "include the calls through what it overrides and its overrides' uses; a constructor's, the objects it builds. Places where the name "
     "appears and the compiler resolved nothing (code this cell does not compile: an `if constexpr` branch, a `when`; a template no "
     "instance uses) are listed after them, apart (with access: counted).",
     {{"names", "strings", names, true, true, nullptr, "name"},
      {"line", "integer", line},
      {"limit", "integer", "At most this many uses of each (default 200)"},
      {"access", "string", "A variable's, data member's or parameter's reads alone, or writes alone", false, false, "read,write"},
      {"as", "string", "field: not its uses but what holds it, of a class, struct or enum: the data members whose types have it (itself, "
                       "T*, T&, T^, or a container of those: std::Vector<T*>), each marked how, and the lambdas that capture it by a capture "
                       "written out",
       false, false, "field"}}},
    {"callers",
     "Who calls a function or writes a variable, a line per function: ask it before references when the functions are enough. "
     "The functions that use a declaration, each once under its file, with its number of uses and the line of its first: references by function "
     "(of a variable or data member, those that write it say so).",
     {{"names", "strings", names, true, true, nullptr, "name"},
      {"line", "integer", line},
      {"limit", "integer", "At most this many functions of each (default 200)"},
      {"access", "string", "The functions that read a variable, data member or parameter, or those that write it", false, false, "read,write"}}},
    {"body",
     "A function's or a class's code, instead of reading its file: the text that edit and replace change. "
     "A declaration's text, its first line and every tenth with its number, its comment above it: a function's definition, a "
     "variable's with its initializer, a class's or an enum's. A class or enum of more than 60 lines is an overview: its fields, "
     "comments and one-line functions as written, each function written over several lines as one line, its signature and "
     "`{ ... }` with its number of lines (body CLASS::FUNCTION gives it), a nested class of more than 30 lines so too; full: its "
     "whole text. match, lines: only those lines of its whole text, each with its number, `...` for each gap. rev: its text at a "
     "revision (found there by its name, in another file too); diff: what changed in it since a revision.",
     {{"names", "strings", names, true, true, nullptr, "name"},
      {"line", "integer", line},
      {"limit", "integer", "At most this many lines of each (default 400)"},
      {"full", "boolean", "A class's or an enum's whole text, its functions' bodies too"},
      {"match", "string", "A regular expression (ECMAScript's): only the lines it matches a part of, with context lines around "
                          "each"},
      {"context", "integer", "With match: this many lines before and after each line matched (default 2)"},
      {"lines", "string", "Only the file's lines in this range, as FIRST-LAST or one LINE (with match: of those, the lines "
                          "matched)"},
      {"rev", "string", "A revision (a commit, a branch, a tag): answered from the files as they are there, read through git and parsed, "
                        "nothing resolved"},
      {"diff", "string", "A revision: the declaration's text now against its text there, as a diff's hunks"}}},
    {"implementations",
     "Who derives from a class or overrides a virtual function, which a text search cannot tell. "
     "A class's derived classes at every depth, or a virtual member function's overrides in them, each with its place.",
     {{"names", "strings", names, true, true, nullptr, "name"}, {"line", "integer", line}}},
    {"tests",
     "Which tests to run after a change, instead of all of them: changed, for everything changed since a revision. "
     "The tests that run a declaration's code as far as the compiler can tell: those whose code uses it, or calls a function that "
     "does, at any depth, each with its place and the functions between (by suite when more than limit, after those whose own code "
     "or suite uses it, with the test runner's arguments that run just them), then the test runner's arguments that run them. "
     "Those that reach it only through a call of a virtual function, which runs it only for some objects, are counted apart; of "
     "them, and of tests too many to list, those whose code or suite names its class are listed as the likeliest.",
     {{"names", "strings", names, true, false, nullptr, "name"},
      {"line", "integer", line},
      {"limit", "integer", "At most this many tests of each listed, else their suites (default 50)"},
      {"changed", "string", "A revision (a commit, a branch, a tag), instead of names: the tests that run any function whose code the files "
                            "as they are now change against it (git's diff of the .kpp files, new files too), as one answer; a line "
                            "changed outside any function (a data member, a global) is named, and what it reaches is not looked for"}}},
    {"rename",
     "To rename a declaration everywhere, instead of a search and replace. "
     "Renames a declaration in the program's files themselves: its declarations and every use the compiler resolved (a class's "
     "constructors and destructor with it), or refuses and says why (the new name is taken, a virtual function, the standard "
     "library's, a place where the name is written and the compiler resolved nothing). Onto the name of a member function its "
     "class already has, of the same signature, it merges into that one: every use calls it, and its own declarations are removed. "
     "Answers the places changed, by file, and the lines it made longer than 130 characters, the style's limit.",
     {{"name", "string", name, true, true}, {"to", "string", "The new name", false, true}, {"line", "integer", line}},
     true},
    {"replace",
     "To rewrite a function or a declaration whole without reading its file; for a few lines of one, edit. "
     "Writes a declaration's file with new text in place of the declaration: the lines body shows (its comment above it too), so a "
     "function is changed without reading its file. The new text is given whole, indented as it is to stand. Nothing is written when "
     "the file would not parse with it (the answer is the error) or changed since the program was checked. Answers the new text's "
     "line range. An empty text removes the declaration.",
     {{"name", "string", name, true, true},
      {"text", "string", "The new text: the declaration whole, its lines as they are to stand in the file (empty: the declaration is removed)"},
      {"from", "string", "A file that holds the new text, instead of text"},
      {"line", "integer", line}},
     true},
    {"insertAfter",
     "To add a function or a member after another without reading the file. "
     "Writes a declaration's file with new text after the declaration's last line (a new member function after another, a function "
     "after a class), under the checks of replace. The text's lines are inserted as given: an empty first line where one is to "
     "stand between. Answers the new text's line range.",
     {{"name", "string", name, true, true},
      {"text", "string", "The new text, its lines as they are to stand in the file"},
      {"from", "string", "A file that holds the new text, instead of text"},
      {"line", "integer", line}},
     true},
    {"edit",
     "To change a few lines inside a function without reading its file or sending it whole: body's text is enough to go by. "
     "Writes a declaration's file with one text inside the declaration changed to another: old must be in the lines body shows (its "
     "comment above it too) exactly once, and the new text takes its place, so a line of a function is changed without sending the "
     "function whole. Of several declarations so named, the one old is in. Where old is not there as written, its lines' leading "
     "whitespace is set aside, and the new text moved as far as the file's lines are. Nothing is written when old is there no times "
     "(the answer shows the line most like old's missing one) or several (the answer says how many), or under the checks of replace. "
     "Answers the changed lines.",
     {{"name", "string", name, true, true},
      {"old", "string", "The text to change, as it is in the file: enough of it to be there once"},
      {"new", "string", "The text in its place (none: old is removed)"},
      {"oldFrom", "string", "A file that holds the old text, instead of old"},
      {"newFrom", "string", "A file that holds the new text, instead of new"},
      {"line", "integer", line}},
     true},
    {"effects",
     "Whether a function can change some state, through everything it calls, before reading what it calls. "
     "What a function can change: the data members and globals written by it and by every function it can call, at any depth, a "
     "line per class (Class: field, field (3)), each with the number of functions that write it when more than one; functions: each "
     "on a line of its own with the first function found to write it and its place. A call of a virtual function counts every "
     "override; calls through a function pointer or a std::Function cannot be followed and are listed apart, as are the functions "
     "reached that have no body here.",
     {{"names", "strings", names, true, true, nullptr, "name"},
      {"line", "integer", line},
      {"limit", "integer", "At most this many data members and globals of each (default 200)"},
      {"reads", "boolean", "Those it only reads too"},
      {"functions", "boolean", "Each data member and global on a line of its own, with the first function found to write it and the place"},
      {"depth", "integer", "Only what is reached through this many calls or fewer: 0 the function's own code (default: all)"}}},
    {"callees",
     "What a function calls, without reading its code. "
     "The functions a function calls, each once with the place of the first call: those its own code names, the operators and "
     "constructors it calls without a name, and the destructors it runs; a call of a virtual function lists every override. depth: "
     "what those call too, by depth. Calls through a function pointer or a std::Function cannot be followed and are listed apart.",
     {{"names", "strings", names, true, true, nullptr, "name"},
      {"line", "integer", line},
      {"limit", "integer", "At most this many functions of each (default 200)"},
      {"depth", "integer", "What is reached through this many calls or fewer (default 1: its own code's calls)"}}},
    {"path",
     "How one function reaches another, or that it cannot: whether update can end in save. "
     "One shortest chain of calls from a function to another, each function with its place and the line it makes the next call at, or that the first cannot reach the second "
     "through the calls that can be followed (a virtual call: every override; not those through a function pointer or a "
     "std::Function, which are listed).",
     {{"names", "strings", "Two functions' names as code writes them: the one the chain starts at, then the one it ends at", true, true}}},
    {"type",
     "What an `auto` is and which overload a call picks, without reading the declarations. "
     "The types on a line of a file, as the compiler resolved them: of each `auto` local declared there and of each call made there, a "
     "call with the overload it resolved to and its place. With an expression after the place, as it is written on the line: that "
     "expression's type (and the function it calls).",
     {{"place", "string", "FILE:LINE (the file from the project's folder, or absolute), then the expression on that line when one is meant: "
                          "src/Box.kpp:12, or src/Box.kpp:12 box.volume()",
       true, true}}},
    {"layout",
     "A class's size, offsets and padding, for work on memory and cache use. "
     "A class's or struct's size and alignment, and each part's offset and size in its order in memory: its vtable pointer, its base "
     "classes and its data members, with the bytes of padding after each. For the configuration checked. A template's instance is "
     "named with its arguments (Pair<i32, f32>), one the program's data members, globals or aliases have.",
     {{"names", "strings", names, true, true, nullptr, "name"}}},
    {"outline",
     "What a file holds, instead of reading it: ask it first of a file you do not know, with depth 0 of a long one. "
     "A file's declarations, nested as they are: each with its line and declaration (its kind where the text does not show it). rev: the file's at a revision.",
     {{"paths", "strings", "The files' paths, one or several, each answered in turn: from the project's folder, or absolute", true, true, nullptr,
       "path,file,files"},
      {"depth", "integer", "Only the declarations nested this deep or less, a namespace's as its own: 0 a file's classes and functions, 1 "
                           "their members too, not their nested types' (default: all); a declaration cut so says how many are in it"},
      {"rev", "string", "A revision (a commit, a branch, a tag): answered from the files as they are there, read through git and parsed, "
                        "nothing resolved"}}},
    {"check",
     "Whether the program compiles now, without a build: after edits, with sinceLast, only what they broke or mended. "
     "The program's errors and warnings as its files are now (path:line:column: severity: message; several of one message: the message "
     "once, then their places by file, at most 5 a file, the project's first), and what was checked: the configuration, whether with "
     "tests, the project's folder's name and its git branch. sinceLast: only what changed since this "
     "client's last check with sinceLast: the errors and warnings that are new, where those that are gone were, and how many are as "
     "before (one that only moved to another line is as before); the client's first answers as check does.",
     {{"sinceLast", "boolean", "Only what is new and what is gone since this client's last check with sinceLast"},
      {"client", "string", "With sinceLast: who asks, when several share one way of asking (default: kpp query's runs are one client, "
                           "each kpp --mcp server its own)"}}},
  });
  return tools;
}

// The part of a declaration's text body shows (its match, context and lines): all of it when none is given.
struct BodyCut
{
  bool matching = false;
  std::regex match;
  size_t context = 2;
  size_t first = 0, last = SIZE_MAX; // the file's lines
  bool any() const { return this->matching || this->first != 0 || this->last != SIZE_MAX; }
};

struct Queries
{
  Server& server;
  const KeptProgram& program;
  fs::path folder; // places are written from it
  BodyCut cut;     // body's

  GlobalScope& global() const { return *this->program.global; }

  // ---- places ----

  std::string pathOf(const ParsedFile* f) const
  {
    std::error_code ec;
    fs::path path = fs::absolute(fs::path(f->path), ec).lexically_normal();
    fs::path relative = path.lexically_relative(this->folder);
    if (!relative.empty() && relative.begin()->string() != "..")
      return relative.generic_string();
    return path.generic_string();
  }

  static std::string firstLineOfFile(const fs::path& path)
  {
    std::string line;
    if (FILE* f = fopen(path.string().c_str(), "rb"))
    {
      char buffer[1024];
      line.assign(buffer, fread(buffer, 1, sizeof buffer, f));
      fclose(f);
    }
    return line.substr(0, line.find_first_of("\r\n"));
  }

  // The branch of the git checkout the folder is in (a worktree's own), empty when it is in none or on no branch.
  static std::string branchOf(const fs::path& folder)
  {
    std::error_code ec;
    for (fs::path at = folder; !at.empty(); at = at.parent_path())
    {
      fs::path git = at / ".git";
      if (fs::exists(git, ec))
      {
        if (!fs::is_directory(git, ec))
        {
          // (a worktree's: a file that names its folder in the repository)
          std::string line = firstLineOfFile(git);
          if (line.compare(0, 8, "gitdir: ") != 0)
            return std::string();
          fs::path named(line.substr(8));
          git = named.is_relative() ? at / named : named;
        }
        std::string head = firstLineOfFile(git / "HEAD");
        static const std::string prefix = "ref: refs/heads/";
        return head.compare(0, prefix.size(), prefix) == 0 ? head.substr(prefix.size()) : std::string();
      }
      if (at == at.parent_path())
        break;
    }
    return std::string();
  }

  // The project an answer is of, as it names it where a session may be asking about another checkout's: its folder
  // and its branch.
  std::string project() const
  {
    std::string branch = branchOf(this->folder);
    return this->folder.generic_string() + (branch.empty() ? "" : " (branch " + branch + ")");
  }

  size_t lineOf(const ParsedFile* f, uint32_t token) { return this->server.startsOf(f).line((*f->tokens)[token].offset); }

  static bool hasTokens(const Decl* d) { return d->file && d->file->tokens && !d->file->tokens->empty() && !d->file->path.empty() && d->file->path[0] != '<'; }

  // The token a declaration's place is: its name's, else its first.
  static uint32_t placeToken(const Decl* d)
  {
    uint32_t t = declarationNameToken(d);
    return t != UINT32_MAX && t < d->file->tokens->size() ? t : std::min<uint32_t>(d->token, uint32_t(d->file->tokens->size() - 1));
  }

  std::string place(const Decl* d)
  {
    if (!hasTokens(d))
      return "(built in)";
    return this->pathOf(d->file) + ":" + std::to_string(this->lineOf(d->file, placeToken(d)));
  }

  // A file's line (from 1) without the spaces at its ends, cut at limit bytes (at a character's start).
  std::string lineText(const ParsedFile* f, size_t line, size_t limit = 160)
  {
    const LineStarts& starts = this->server.startsOf(f);
    if (line == 0 || line > starts.size())
      return std::string();
    size_t from = starts[line - 1], to = line < starts.size() ? starts[line] : f->text.size();
    while (from < to && (f->text[from] == ' ' || f->text[from] == '\t'))
      ++from;
    while (to > from && (f->text[to - 1] == ' ' || f->text[to - 1] == '\t' || f->text[to - 1] == '\r' || f->text[to - 1] == '\n'))
      --to;
    std::string text(f->text.substr(from, to - from));
    if (text.size() <= limit)
      return text;
    size_t cut = limit;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
      --cut;
    return text.substr(0, cut) + "...";
  }

  // The longest line kpp's style takes (code-style.md), in characters.
  static constexpr size_t MAX_LINE = 130;

  // The characters (UTF-8's) of the line of text that holds offset at, without its line end.
  static size_t lineWidth(std::string_view text, size_t at)
  {
    size_t before = at ? text.rfind('\n', at - 1) : std::string_view::npos;
    size_t from = before == std::string_view::npos ? 0 : before + 1, to = std::min(text.find('\n', at), text.size());
    if (to > from && text[to - 1] == '\r')
      --to;
    size_t width = 0;
    for (size_t k = from; k < to; ++k)
      width += (static_cast<unsigned char>(text[k]) & 0xC0) != 0x80;
    return width;
  }

  // ---- names ----

  // A test's or a generator's name as written, from what follows the parser's prefix: `NAME__<16 hex digits>_<count>`
  // (testSuffix) is NAME, which may hold `__` itself.
  static std::string writtenTestName(const std::string& rest)
  {
    size_t last = rest.rfind('_');
    size_t mark = last != std::string::npos && last >= 18 ? last - 18 : std::string::npos;
    return mark != std::string::npos && rest.compare(mark, 2, "__") == 0 ? rest.substr(0, mark) : rest;
  }

  // A qualified name the parser wrote (parseTest, parseGenerate, a suite's namespace; a --tests build's renamed main) as
  // the code that made it writes it: a test's function or its fixture's body `test SUITE::NAME`, a generator's body
  // `generate SUITE::NAME`, a suite's namespace SUITE, the program's main `main`. Any other name as it is.
  static std::string shownName(const std::string& name)
  {
    if (name.find("__kpp_") == std::string::npos)
      return name;
    std::vector<std::string> parts;
    for (size_t from = 0;;)
    {
      size_t colons = name.find("::", from);
      parts.push_back(name.substr(from, colons == std::string::npos ? std::string::npos : colons - from));
      if (colons == std::string::npos)
        break;
      from = colons + 2;
    }
    std::string word, out;
    for (size_t i = 0; i < parts.size(); ++i)
    {
      std::string part = parts[i];
      if (part == "__kpp_program_main")
        part = "main";
      else if (part.compare(0, 12, "__kpp_suite_") == 0)
        part = part.substr(12);
      else if (part.compare(0, 11, "__kpp_test_") == 0)
        word = "test", part = writtenTestName(part.substr(11));
      else if (part.compare(0, 14, "__kpp_fixture_") == 0 || part.compare(0, 16, "__kpp_generator_") == 0)
      {
        bool fixture = part[6] == 'f';
        word = fixture ? "test" : "generate";
        part = writtenTestName(part.substr(fixture ? 14 : 16));
        if (i + 1 < parts.size() && (parts[i + 1] == "__kpp_body" || parts[i + 1] == "__kpp_generate"))
          ++i;
      }
      out += (out.empty() ? "" : "::") + part;
    }
    return word.empty() ? out : word + " " + out;
  }

  // What the parser and the driver write that no code names, which an answer never shows: a test's, a generator's and a
  // suite's registration; a fixture's or a generator's class (the test is its body, __kpp_body), its constructor and
  // the function that runs it (each of whose tokens stands at the test's place); the driver's sources' (the test runner's).
  static bool hidden(const Decl* d, const std::string& own)
  {
    if (d->file && isGeneratedSource(d->file->path))
      return true;
    if (own.compare(0, 6, "__kpp_") != 0 || own == "__kpp_program_main" || own == "__kpp_body" || own == "__kpp_generate")
      return false;
    if (own.find("_registered_") != std::string::npos || own.compare(0, 14, "__kpp_fixture_") == 0 || own.compare(0, 16, "__kpp_generator_") == 0 ||
        own.compare(0, 15, "__kpp_generate_") == 0)
      return true;
    return own.compare(0, 11, "__kpp_test_") == 0 && atOnePlace(d);
  }

  // Whether each token of a declaration stands at one place: the parser wrote it all (Parser::synthesize).
  static bool atOnePlace(const Decl* d)
  {
    if (!d->file || !d->file->tokens || d->endToken <= d->token + 1)
      return false;
    const std::vector<Token>& tokens = *d->file->tokens;
    size_t end = std::min<size_t>(d->endToken, tokens.size());
    for (size_t t = d->token + 1; t < end; ++t)
      if (tokens[t].offset != tokens[d->token].offset)
        return false;
    return true;
  }

  // A symbol's own name and scope as code writes them (shownName's): false for one an answer never shows.
  static bool written(const Server::Cache::Symbol& s, std::string& own, std::string& container)
  {
    if (hidden(s.decl, s.name))
      return false;
    std::string full = shownName(s.container.empty() ? s.name : s.container + "::" + s.name);
    for (const char* word : {"test ", "generate "})
      if (full.compare(0, strlen(word), word) == 0)
        full = full.substr(strlen(word));
    size_t colons = full.rfind("::");
    own = colons == std::string::npos ? full : full.substr(colons + 2);
    container = colons == std::string::npos ? std::string() : full.substr(0, colons);
    return true;
  }

  // Calls f(symbol, own, lower, container) for each symbol an answer shows, with its names as code writes them.
  template<class F>
  void eachSymbol(F f)
  {
    this->server.knowSymbols(this->program);
    std::string own, lowered, container;
    for (const Server::Cache::Symbol& s : this->server.cache.symbols)
    {
      if (s.name.find("__kpp_") == std::string::npos && s.container.find("__kpp_") == std::string::npos && !(s.decl->file && isGeneratedSource(s.decl->file->path)))
      {
        f(s, s.name, s.lower, s.container);
        continue;
      }
      if (!written(s, own, container))
        continue;
      lowered = lower(own);
      f(s, own, lowered, container);
    }
  }

  // A written name without the word that says what it is (`test Box`, `suite Counting`: Box, Counting).
  static std::string withoutWord(const std::string& name)
  {
    for (const char* word : {"test ", "generate ", "suite "})
      if (name.compare(0, strlen(word), word) == 0)
        return name.substr(strlen(word));
    return name;
  }

  std::string qualified(Decl* d)
  {
    if (this->program.global)
      return shownName(this->server.qualifiedNameShown(this->program, d));
    // (a file parsed alone: as its declarations nest)
    std::string name = declarationName(d, *this->program.symbols);
    for (const Decl* p = d->parent; p; p = p->parent)
      if (std::string own = declarationName(p, *this->program.symbols); !own.empty())
        name = own + "::" + name;
    return shownName(name);
  }

  // What an answer about the declarations a name found calls them: their one qualified name (Radar::getPictureBox is
  // Entity::getPictureBox, which Radar inherits; overloads share theirs), else the name as written.
  std::string named(const std::vector<Decl*>& found, const std::string& name)
  {
    std::string one;
    for (Decl* d : found)
      if (std::string q = this->qualified(d); one.empty())
        one = q;
      else if (q != one)
        return name;
    return one.empty() ? name : one;
  }

  // A declaration's kind and qualified name, as an answer's line starts: `function Box::grow`, `test Counting::Empty`,
  // `suite Counting`.
  std::string title(Decl* d)
  {
    std::string name = this->qualified(d);
    if (name.compare(0, 5, "test ") == 0 || name.compare(0, 9, "generate ") == 0)
      return name;
    if (d->kind == NodeKind::NamespaceDecl && declarationName(d, *this->program.symbols).compare(0, 12, "__kpp_suite_") == 0)
      return "suite " + name;
    // (the qualified name shows a member: `function Box::grow`, `field Box::width`)
    std::string kind = this->server.kindWord(d);
    if (kind == "member function")
      kind = "function";
    else if (kind == "data member")
      kind = "field";
    return kind + " " + name;
  }

  // A member the parser writes (an enum's checkValid, its UnderlyingType when none is written): it starts at its owner's
  // first token, or each of its tokens stands at one place.
  static bool writtenByParser(const Decl* m, const Decl* owner) { return (owner && m->token == owner->token && m->file == owner->file) || atOnePlace(m); }

  // The `super` a class gets (Parser::implicitSuper): its first base, which no code declares.
  static bool isImplicitSuper(const Decl* d) { return d->kind == NodeKind::UsingAliasDecl && (d->flags & DF_Implicit); }

  // What a class's head says after its name: ` final`, its bases as written (` : public Shape, public Labelled`), else
  // nothing.
  std::string basesOf(const Decl* d)
  {
    if (d->kind != NodeKind::ClassDecl)
      return std::string();
    std::string written = this->text(d, false);
    size_t colon = written.find(" : ");
    std::string head = written.substr(0, colon);
    bool isFinal = head.size() > 6 && head.compare(head.size() - 6, 6, " final") == 0;
    return (isFinal ? " final" : "") + (colon == std::string::npos ? std::string() : written.substr(colon));
  }

  // The function a token of f is in (a test's, as written), else the class whose member's initializer it is in, else
  // "(file scope)".
  std::string enclosing(const ParsedFile* f, uint32_t token)
  {
    if (FunctionDecl* function = enclosingFunction(f->decls, token))
      return this->qualified(function);
    if (Decl* type = enclosingType(this->program.global, f->decls, token, nullptr))
      return this->qualified(type);
    return "(file scope)";
  }

  static bool isType(const Decl* d)
  {
    return d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::NamespaceDecl;
  }

  static std::string lower(std::string s)
  {
    for (char& c : s)
      c = char(tolower((unsigned char)c));
    return s;
  }

  static bool scopeMatches(const std::string& container, const std::string& scope)
  {
    return scope.empty() || container == scope ||
           (container.size() > scope.size() + 2 && container.compare(container.size() - scope.size(), scope.size(), scope) == 0 &&
            container.compare(container.size() - scope.size() - 2, 2, "::") == 0);
  }

  // A name as code writes it, in parts (`shapes::Box::area`: shapes, Box, area), without template arguments, a call's
  // parentheses and spaces; an operator's name whole (`Box::operator==`). Empty when there is no name.
  static std::vector<std::string> nameParts(const std::string& written)
  {
    std::string name;
    size_t op = written.find("operator");
    std::string head = op == std::string::npos ? written : written.substr(0, op);
    int depth = 0;
    for (char c : head)
    {
      if (c == '(' && depth == 0)
        break;
      if (c == '<')
        ++depth;
      else if (c == '>')
        depth = std::max(0, depth - 1);
      else if (depth == 0 && c != ' ' && c != '\t')
        name += c;
    }
    if (op != std::string::npos)
      for (char c : written.substr(op))
        if (c != ' ' && c != '\t')
          name += c;
    std::vector<std::string> parts;
    size_t from = name.compare(0, 2, "::") == 0 ? 2 : 0;
    while (from <= name.size())
    {
      size_t colons = name.find("::", from);
      // (an operator's own `::`-free spelling: `operator()`, `operator<=>`)
      if (colons != std::string::npos && name.compare(from, 8, "operator") == 0)
        colons = std::string::npos;
      std::string part = name.substr(from, colons == std::string::npos ? std::string::npos : colons - from);
      if (!part.empty())
        parts.push_back(part);
      if (colons == std::string::npos)
        break;
      from = colons + 2;
    }
    return parts;
  }

  // A qualified name without its template arguments (`StaticWakeable<3>`: StaticWakeable), as a template's members' scope
  // is written.
  static std::string withoutArguments(const std::string& name)
  {
    std::string out;
    int depth = 0;
    for (char c : name)
      if (c == '<')
        ++depth;
      else if (c == '>')
        depth = std::max(0, depth - 1);
      else if (depth == 0)
        out += c;
    return out;
  }

  // Whether a written name is a place, FILE.kpp:LINE: no declaration's name ends in `.kpp`, so it is never NAME:LINE.
  static bool isPlace(const std::string& name)
  {
    size_t colon = name.rfind(':');
    if (colon == std::string::npos || colon < 4 || colon + 1 >= name.size() || name.find_first_not_of("0123456789", colon + 1) != std::string::npos)
      return false;
    return lower(name.substr(colon - 4, 4)) == ".kpp";
  }

  // A file of the program by its path, else the one file whose path ends with it (OrbitalLogistics.kpp,
  // Space/OrbitalLogistics.kpp).
  const ParsedFile* fileEndingIn(const std::string& path, std::string& error)
  {
    if (const ParsedFile* f = this->fileNamed(path, error))
      return f;
    std::string tail = "/" + fs::path(path).generic_string();
    std::vector<const ParsedFile*> ending;
    for (const ParsedFile* f : this->program.files)
      if (f->tokens && !f->path.empty() && f->path[0] != '<')
        if (std::string shown = "/" + this->pathOf(f); shown.size() >= tail.size() && shown.compare(shown.size() - tail.size(), tail.size(), tail) == 0)
          ending.push_back(f);
    if (ending.size() == 1)
    {
      error.clear();
      return ending[0];
    }
    if (ending.size() > 1)
    {
      error = std::to_string(ending.size()) + " files of the program end in " + path + ": a longer path picks one";
      for (size_t k = 0; k < ending.size() && k < 5; ++k)
        error += "\n  " + this->pathOf(ending[k]);
    }
    return nullptr;
  }

  // The declaration a place means: the innermost one whose lines, its comment's too, hold the line (a member function's,
  // not its class's); a namespace only as a suite.
  std::vector<Decl*> declarationAt(const std::string& place, std::string& error)
  {
    size_t colon = place.rfind(':');
    const ParsedFile* f = this->fileEndingIn(place.substr(0, colon), error);
    if (!f)
      return {};
    size_t line = size_t(std::stoull(place.substr(colon + 1)));
    Decl* innermost = nullptr;
    std::function<void(Span<Decl*>, const Decl*)> walk = [&](Span<Decl*> decls, const Decl* owner)
    {
      for (Decl* d : decls)
      {
        if (d->file != f || d->builtin || !hasTokens(d) || writtenByParser(d, owner) || isImplicitSuper(d))
          continue;
        size_t first = 0, last = 0;
        this->linesOf(d, first, last);
        if (line < this->commentStart(f, first) || line > last)
          continue;
        if (d->kind != NodeKind::NamespaceDecl || this->title(d).compare(0, 6, "suite ") == 0)
          innermost = d;
        walk(childrenOf(d), d);
        if (d->kind == NodeKind::EnumDecl)
          walk(static_cast<EnumDecl*>(d)->members, d);
        return;
      }
    };
    walk(f->decls, nullptr);
    if (!innermost)
    {
      size_t lines = this->server.startsOf(f).size();
      error = this->pathOf(f) + ":" + std::to_string(line) + " is in no declaration" +
              (line > lines ? " (the file has " + std::to_string(lines) + " lines)" : "; outline " + this->pathOf(f) + " lists the file's");
      return {};
    }
    return {this->server.canonical(this->global(), innermost)};
  }

  // lookup's, a place in a member meaning the class or enum it is in.
  std::vector<Decl*> typesLookedUp(const std::string& name, std::string& error)
  {
    std::vector<Decl*> found = this->lookup(name, error);
    if (isPlace(name))
      for (Decl*& d : found)
      {
        Decl* type = d;
        while (type && type->kind != NodeKind::ClassDecl && type->kind != NodeKind::EnumDecl)
          type = type->parent;
        if (Decl* owner = type ? type : this->global().owningClass(d))
          d = this->server.canonical(this->global(), owner);
      }
    return found;
  }

  // The declarations a written name means (lookup's), one per declaration with its others (canonical), in the
  // source's order: the program's names whose last part is the name's and whose scopes end with the rest. An
  // unqualified name that names a type means the type, not its constructors. An enum's member functions too (the
  // symbols' list has its enumerators), and a class's member that only a base declares, the nearest base's. None:
  // error says so, with the names most like it.
  std::vector<Decl*> lookup(const std::string& name, std::string& error)
  {
    if (isPlace(name))
      return this->declarationAt(name, error);
    std::vector<std::string> parts = nameParts(withoutWord(name));
    if (parts.empty())
    {
      error = "no name given";
      return {};
    }
    std::string last = parts.back(), scope;
    for (size_t i = 0; i + 1 < parts.size(); ++i)
      scope += (i ? "::" : "") + parts[i];
    std::vector<Decl*> found;
    auto add = [&](Decl* d)
    {
      Decl* one = this->server.canonical(this->global(), d);
      if (std::find(found.begin(), found.end(), one) == found.end())
        found.push_back(one);
    };
    // (an operator function's name as written, whatever its spaces: `operator new`, `operator bool`)
    bool isOperator = last.compare(0, 8, "operator") == 0;
    auto isNamed = [&](const Server::Cache::Symbol& s, const std::string& own)
    {
      return own == last || (isOperator && own.compare(0, 8, "operator") == 0 && this->operatorName(s.decl) == last);
    };
    this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string&, const std::string& container)
    {
      if (isNamed(s, own) && scopeMatches(container, scope))
        add(s.decl);
    });
    if (found.empty() && !scope.empty())
    {
      std::string inner;
      for (Decl* owner : this->lookup(scope, inner))
        if (owner->kind == NodeKind::EnumDecl)
          for (Decl* m : static_cast<EnumDecl*>(owner)->members)
            if (declarationName(m, *this->program.symbols) == last)
              add(m);
    }
    if (found.empty() && !scope.empty())
    {
      // A class's member that a base of it declares, as C++ finds Inserter::isActive in UpdatableEntity: the nearest
      // base's.
      std::string inner;
      for (Decl* owner : this->lookup(scope, inner))
      {
        if (owner->kind != NodeKind::ClassDecl || !found.empty())
          continue;
        std::vector<ClassDecl*> chain;
        this->server.classesOf(this->global(), owner, chain);
        std::vector<std::string> bases;
        for (size_t i = 1; i < chain.size(); ++i)
          bases.push_back(withoutArguments(this->qualified(chain[i])));
        size_t nearest = bases.size();
        std::vector<std::pair<size_t, Decl*>> inherited;
        this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string&, const std::string& container)
        {
          if (isNamed(s, own))
            for (size_t i = 0; i < bases.size(); ++i)
              if (container == bases[i])
              {
                inherited.push_back({i, s.decl});
                nearest = std::min(nearest, i);
              }
        });
        for (const auto& [i, d] : inherited)
          if (i == nearest)
            add(d);
      }
    }
    if (found.empty())
    {
      error = "nothing is named " + name + " in the program of " + this->project() + this->namedElsewhere(last, scope) + this->namesLike(last, scope);
      return {};
    }
    if (parts.size() == 1 && std::any_of(found.begin(), found.end(), isType))
      found.erase(std::remove_if(found.begin(), found.end(), [](Decl* d) { return !isType(d); }), found.end());
    std::sort(found.begin(), found.end(), [](const Decl* a, const Decl* b)
              { return std::make_pair(a->file ? a->file->index : 0, a->token) < std::make_pair(b->file ? b->file->index : 0, b->token); });
    return found;
  }

  // An operator function's own name as written, without its spaces (`operator==`, `operatornew`, `operatorbool`).
  std::string operatorName(Decl* d)
  {
    std::string name = this->qualified(d);
    size_t at = name.rfind("::operator");
    std::string out;
    for (char c : at == std::string::npos ? name : name.substr(at + 2))
      if (c != ' ' && c != '\t')
        out += c;
    return out;
  }

  // What a scoped name that is not there may have meant: the declarations of its last part in other scopes (A::f, when
  // it is B that has an f); at most five.
  std::string namedElsewhere(const std::string& last, const std::string& scope)
  {
    if (scope.empty())
      return std::string();
    // (overloads once: by their one qualified name)
    std::vector<std::pair<std::string, Decl*>> others;
    this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string&, const std::string& container)
    {
      if (own != last || container.empty())
        return;
      std::string title = this->title(s.decl);
      if (std::none_of(others.begin(), others.end(), [&](const auto& other) { return other.first == title; }))
        others.push_back({title, s.decl});
    });
    // (the program's own before a library's)
    std::stable_partition(others.begin(), others.end(), [](const auto& other) { return !(other.second->file && other.second->file->isLibrary); });
    std::string out;
    for (size_t k = 0; k < others.size() && k < 5; ++k)
      out += (k ? "\n  " : "; did you mean:\n  ") + others[k].first + "  " + this->place(others[k].second);
    if (others.size() > 5)
      out += "\n  ... " + std::to_string(others.size() - 5) + " more (find " + last + " lists them)";
    return out;
  }

  // The names most like a name that is not there: of any case, else starting with it, else holding it; at most five.
  std::string namesLike(const std::string& last, const std::string& scope)
  {
    std::string want = lower(last), wantScope = lower(scope);
    std::vector<std::pair<std::pair<int, size_t>, const Server::Cache::Symbol*>> ranked;
    this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string& lowered, const std::string& container)
    {
      if (!wantScope.empty() && !scopeMatches(lower(container), wantScope))
        return;
      int rank = lowered == want ? 0 : lowered.compare(0, want.size(), want) == 0 ? 1 : lowered.find(want) != std::string::npos ? 2 : -1;
      if (rank >= 0)
        ranked.push_back({{rank, own.size()}, &s});
    });
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string out;
    for (size_t k = 0; k < ranked.size() && k < 5; ++k)
    {
      const Server::Cache::Symbol& s = *ranked[k].second;
      out += (k ? "\n  " : "; names like it:\n  ") + this->title(s.decl) + "  " + this->place(s.decl);
    }
    return out;
  }

  // Of several declarations, the one at line (its name's or its definition's line), else the one whose text holds it (a
  // use's line in references: the function it is in); all when line is 0.
  std::vector<Decl*> atLine(std::vector<Decl*> found, int64_t line, const std::string& name, std::string& error)
  {
    if (line <= 0 || found.empty())
      return found;
    std::vector<Decl*> kept;
    for (int pass = 0; pass < 2 && kept.empty(); ++pass)
      for (Decl* d : found)
        for (Decl* x : {d, this->global().definitionOf(d)})
        {
          if (!x || !hasTokens(x))
            continue;
          uint32_t last = std::min<uint32_t>(std::max(x->endToken, x->token + 1), uint32_t(x->file->tokens->size())) - 1;
          if (pass == 0 ? int64_t(this->lineOf(x->file, placeToken(x))) == line
                        : int64_t(this->lineOf(x->file, x->token)) <= line && line <= int64_t(this->lineOf(x->file, last)))
          {
            kept.push_back(d);
            break;
          }
        }
    if (kept.empty())
    {
      error = "no declaration of " + name + " is on line " + std::to_string(line) + " or holds it; its declarations:";
      for (Decl* d : found)
        error += "\n  " + this->title(d) + "  " + this->place(d);
    }
    return kept;
  }

  // ---- texts ----

  // The text from token a to token b (inclusive) of f, its spaces and line breaks one space, cut at limit bytes.
  static std::string spelled(const ParsedFile* f, uint32_t a, uint32_t b, size_t limit = 200)
  {
    const std::vector<Token>& tokens = *f->tokens;
    if (a > b || b >= tokens.size())
      return std::string();
    std::string out;
    bool space = false;
    for (size_t i = tokens[a].offset; i < size_t(tokens[b].offset) + tokens[b].length && i < f->text.size(); ++i)
    {
      char c = f->text[i];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        space = !out.empty();
      else
      {
        if (space)
          out += ' ';
        space = false;
        out += c;
      }
      if (out.size() >= limit)
      {
        out += "...";
        break;
      }
    }
    return out;
  }

  // A variable's or data member's initializer as written (` = 1`, `{2, 3}`), empty for none: from its name to the end
  // of its declarator.
  std::string initializerOf(const Decl* d)
  {
    if (d->kind != NodeKind::VariableDecl || !hasTokens(d) || !static_cast<const VariableDecl*>(d)->init)
      return std::string();
    const std::vector<Token>& tokens = *d->file->tokens;
    uint32_t name = declarationNameToken(d);
    if (name == UINT32_MAX || name + 1 >= tokens.size())
      return std::string();
    uint32_t from = name + 1, end = from;
    int depth = 0;
    for (; end < tokens.size(); ++end)
    {
      const Token& t = tokens[end];
      if (t.getKind() != TokenKind::Punctuator)
        continue;
      P p = P(t.id);
      if (p == P::LParen || p == P::LBracket || p == P::LBrace)
        ++depth;
      else if ((p == P::RParen || p == P::RBracket || p == P::RBrace) && --depth < 0)
        break;
      else if (depth == 0 && (p == P::Comma || p == P::Semi))
        break;
    }
    if (end <= from)
      return std::string();
    std::string text = spelled(d->file, from, end - 1, 120);
    return text.empty() ? text : (text[0] == '=' ? " " : "") + text;
  }

  // What a declaration is, as its declaration writes it: hover's text, with a variable's initializer and, with
  // prefix, what is written before it (a template's header, attributes).
  std::string text(const Decl* d, bool prefix)
  {
    std::string out = this->server.declarationText(this->program, d);
    // (a --tests build's main, renamed)
    if (size_t at = out.find("__kpp_program_main"); at != std::string::npos)
      out.replace(at, 18, "main");
    if (d->kind == NodeKind::VariableDecl && out.find("  // ") == std::string::npos)
      out += this->initializerOf(d);
    if (prefix && hasTokens(d))
    {
      uint32_t start = this->server.prefixedStart(this->program, *d->file->tokens, d);
      if (start < d->token)
        out = spelled(d->file, start, d->token - 1) + " " + out;
    }
    return out;
  }

  // A declaration's comment (hover's), else its other declaration's (the in-class one of a member defined outside it, a
  // class's definition's).
  std::string comment(Decl* d)
  {
    std::string text = this->server.docComment(this->program, d);
    if (text.empty())
      if (Decl* one = this->server.canonical(this->global(), d); one != d)
        text = this->server.docComment(this->program, one);
    if (text.empty())
      if (Decl* defined = this->global().definitionOf(d); defined && defined != d)
        text = this->server.docComment(this->program, defined);
    return text;
  }

  static std::string firstLine(const std::string& text)
  {
    size_t end = text.find('\n');
    return end == std::string::npos ? text : text.substr(0, end) + " ...";
  }

  // Each line of a comment after indent and `// `.
  static std::string commentLines(const std::string& text, const std::string& indent)
  {
    std::string out;
    size_t from = 0;
    while (from <= text.size())
    {
      size_t end = text.find('\n', from);
      std::string line = text.substr(from, end == std::string::npos ? std::string::npos : end - from);
      out += "\n" + indent + (line.empty() ? "//" : "// " + line);
      if (end == std::string::npos)
        break;
      from = end + 1;
    }
    return out;
  }

  // A note after an answer while the program has errors: what they leave unresolved is not in it.
  std::string errorsNote()
  {
    size_t errors = 0;
    for (const auto& [key, entry] : this->server.checkedDiagnostics)
      for (const Diagnostic& d : entry.second)
        errors += d.severity == 1;
    if (!errors)
      return std::string();
    return "\nnote: the program has " + std::to_string(errors) + (errors == 1 ? " error" : " errors") +
           " now (check lists them): a use in code an error leaves unresolved is not above";
  }

  // Whether a name holds a text's letters in order (lowered and want: of one case), each at a word's start (the name's
  // first letter, a capital after a small letter or a digit, a digit after a letter, the letter after `_`) or later in
  // the word of the one before it: `boxgr` is in BoxGrows, `roleof` is not in ErrorFileOffset.
  static bool holdsAtWordStarts(const std::string& own, const std::string& lowered, const std::string& want)
  {
    size_t q = 0;
    for (char c : lowered)
      if (q < want.size() && c == want[q])
        ++q;
    if (q < want.size() || want.empty() || own.size() != lowered.size())
      return false;
    auto starts = [&](size_t i)
    {
      if (i == 0)
        return true;
      unsigned char c = own[i], before = own[i - 1];
      if (before == '_' || before == ':' || before == ' ')
        return c != '_';
      if (isupper(c))
        return !isupper(before) || (i + 1 < own.size() && islower((unsigned char)own[i + 1]));
      return isdigit(c) ? !isdigit(before) : false;
    };
    // at[i]: the letters so far end at the name's letter i; any: they end before it; word: before it in its word.
    size_t n = lowered.size();
    std::vector<char> at(n, 0), next(n, 0);
    for (size_t k = 0; k < want.size(); ++k)
    {
      bool any = false, word = false, found = false;
      for (size_t i = 0; i < n; ++i)
      {
        bool start = starts(i);
        if (start)
          word = false;
        next[i] = lowered[i] == want[k] && (k == 0 ? start : start ? any : word);
        any = any || at[i];
        word = word || at[i];
        found = found || next[i];
      }
      if (!found)
        return false;
      at.swap(next);
    }
    return true;
  }

  // ---- the tools ----

  // A list's row under its file: its line (0: none, a built-in declaration's), its text, and the lines below it, each
  // after "\n  ".
  struct FiledRow
  {
    std::string path;
    size_t line;
    std::string head, below;
  };

  // Rows under their files, as references lists its lines, since a path repeated on each row is most of a list: each
  // file on a line of its own, in the order of its first row, then its rows by line, each led by its line. A list of one row
  // stays on one line, `head  path:line`. inOrder: the rows keep their order (a chain), a file heading each run of them.
  static std::string byFile(const std::vector<FiledRow>& rows, bool inOrder = false)
  {
    auto placeOf = [](const FiledRow& r) { return r.line ? r.path + ":" + std::to_string(r.line) : r.path; };
    if (rows.size() == 1)
      return rows[0].head + "  " + placeOf(rows[0]) + rows[0].below;
    std::vector<std::vector<const FiledRow*>> runs;
    std::map<std::string, size_t> runOf;
    for (const FiledRow& r : rows)
    {
      if (inOrder ? runs.empty() || runs.back()[0]->path != r.path : !runOf.count(r.path))
      {
        runOf[r.path] = runs.size();
        runs.emplace_back();
      }
      runs[inOrder ? runs.size() - 1 : runOf[r.path]].push_back(&r);
    }
    if (!inOrder)
      for (auto& run : runs)
        std::stable_sort(run.begin(), run.end(), [](const FiledRow* a, const FiledRow* b) { return a->line < b->line; });
    std::string out;
    for (const auto& run : runs)
    {
      out += (out.empty() ? "" : "\n") + run[0]->path;
      for (const FiledRow* r : run)
      {
        std::string below = r->below;
        for (size_t at = below.find('\n'); at != std::string::npos; at = below.find('\n', at + 3))
          below.insert(at + 1, "  ");
        out += "\n  " + (r->line ? std::to_string(r->line) + " " : std::string()) + r->head + below;
      }
    }
    return out;
  }

  FiledRow filedRow(Decl* d, std::string head, std::string below = std::string())
  {
    if (!hasTokens(d))
      return {"(built in)", 0, std::move(head), std::move(below)};
    return {this->pathOf(d->file), this->lineOf(d->file, placeToken(d)), std::move(head), std::move(below)};
  }

  // headed: its first line is the number of names that match the text (when several are answered in turn).
  std::string find(const std::string& query, size_t limit, std::string& error, bool headed = false)
  {
    std::vector<std::string> parts = nameParts(withoutWord(query));
    if (parts.empty())
    {
      error = "no text given";
      return std::string();
    }
    // (`Box::`: every name in Box)
    if (std::string trimmed = query; trimmed.erase(trimmed.find_last_not_of(" \t") + 1).size() >= 2 && trimmed.compare(trimmed.size() - 2, 2, "::") == 0)
      parts.push_back(std::string());
    std::string want = lower(parts.back()), scope;
    for (size_t i = 0; i + 1 < parts.size(); ++i)
      scope += (i ? "::" : "") + lower(parts[i]);
    // Exact names first, then prefixes and substrings, shorter first (workspaceSymbols'), the program's and its
    // libraries' before imported C's and the built-in ones; the text's letters in order only when no name holds the text.
    struct Ranked
    {
      int group, rank;
      std::string own, container;
      const Server::Cache::Symbol* symbol;
    };
    std::vector<Ranked> ranked;
    bool holding = false, isOperator = want.compare(0, 8, "operator") == 0;
    std::string written;
    this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string& own, const std::string& symbolLowered, const std::string& container)
    {
      if (!scope.empty() && !scopeMatches(lower(container), scope))
        return;
      // (an operator function's name as the text has it, without spaces: `operator new`)
      bool spaced = isOperator && symbolLowered.compare(0, 8, "operator") == 0;
      if (spaced)
        written = lower(this->operatorName(s.decl));
      const std::string& lowered = spaced ? written : symbolLowered;
      int rank;
      if (lowered == want)
        rank = 0;
      else if (lowered.compare(0, want.size(), want) == 0)
        rank = 1;
      else if (lowered.find(want) != std::string::npos)
        rank = 2;
      else
      {
        if (holding || !holdsAtWordStarts(own, lowered, want))
          return;
        rank = 3;
      }
      holding = holding || rank < 3;
      bool imported = !hasTokens(s.decl) || s.decl->file->isImported;
      ranked.push_back({rank == 0 ? 0 : imported ? 2 : 1, rank, own, container, &s});
    });
    if (holding)
      ranked.erase(std::remove_if(ranked.begin(), ranked.end(), [](const Ranked& r) { return r.rank == 3; }), ranked.end());
    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b)
    {
      uint32_t af = a.symbol->decl->file ? a.symbol->decl->file->index : 0, bf = b.symbol->decl->file ? b.symbol->decl->file->index : 0;
      return std::make_tuple(a.group, a.rank, a.own.size(), std::cref(a.own), std::cref(a.container), af, a.symbol->decl->token) <
             std::make_tuple(b.group, b.rank, b.own.size(), std::cref(b.own), std::cref(b.container), bf, b.symbol->decl->token);
    });
    if (ranked.empty())
    {
      error = "no name matches " + query + " in the program of " + this->project();
      return std::string();
    }
    std::string out = headed ? std::to_string(ranked.size()) + (ranked.size() == 1 ? " name matches " : " names match ") + query + "\n"
                             : std::string();
    size_t shown = std::min(ranked.size(), limit);
    std::vector<FiledRow> rows;
    for (size_t k = 0; k < shown; ++k)
      rows.push_back(this->filedRow(ranked[k].symbol->decl, this->title(ranked[k].symbol->decl)));
    out += byFile(rows);
    if (ranked.size() > shown)
      out += "\n... " + std::to_string(ranked.size() - shown) + " more (limit shows more; a longer text matches fewer)";
    return out;
  }

  std::string declaration(const std::string& name, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    size_t shown = std::min<size_t>(found.size(), 20);
    std::vector<FiledRow> rows;
    for (size_t k = 0; k < shown; ++k)
    {
      Decl* d = found[k];
      std::string below = "\n  " + this->text(d, true);
      if (std::string c = this->comment(d); !c.empty())
        below += commentLines(c, "  ");
      if (Decl* defined = this->global().definitionOf(d); defined && defined != d && hasTokens(defined))
        below += "\n  defined at " + this->place(defined);
      rows.push_back(this->filedRow(d, this->title(d), below));
    }
    std::string out = byFile(rows);
    if (found.size() > shown)
      out += "\n... " + std::to_string(found.size() - shown) + " more declarations so named: a qualified name narrows them";
    return out + this->errorsNote();
  }

  // The template arguments a name's last part is written with, without spaces (`std::Atomic<SharedPtr<T>>`:
  // `<SharedPtr<T>>`), empty when it has none.
  static std::string argumentsWritten(const std::string& name)
  {
    std::string text;
    for (char c : name)
      if (c != ' ' && c != '\t')
        text += c;
    if (text.empty() || text.back() != '>')
      return std::string();
    int depth = 0;
    for (size_t i = text.size(); i-- > 0;)
      if (text[i] == '>')
        ++depth;
      else if (text[i] == '<' && --depth == 0)
        return text.substr(i);
    return std::string();
  }

  // The template arguments a class's own head names it with (a specialization's: `<bool>`, `<T*>`), without spaces;
  // empty for a class that is none.
  std::string specializationArguments(const Decl* d)
  {
    if (d->kind != NodeKind::ClassDecl || !hasTokens(d))
      return std::string();
    const ClassDecl* c = static_cast<const ClassDecl*>(d);
    if (c->name.empty() || !c->name.last().hasTemplateArgs)
      return std::string();
    uint32_t name = declarationNameToken(d);
    if (name == UINT32_MAX)
      return std::string();
    const Token& token = (*d->file->tokens)[name];
    std::string_view text = d->file->text;
    std::string out;
    int depth = 0;
    for (size_t i = size_t(token.offset) + token.length; i < text.size() && out.size() < 200; ++i)
    {
      char c = text[i];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        continue;
      if (c == '{' || c == ';' || (depth == 0 && c != '<'))
        break;
      out += c;
      depth += c == '<' ? 1 : c == '>' ? -1 : 0;
      if (depth == 0)
        return out;
    }
    return std::string();
  }

  // The class or enum a name means, else null with error. A template's: its primary template, or the specialization
  // the name's arguments are written as its head writes them. An alias's: the class it names (the specialization its
  // type is written as, when there is one). note: what the answer says first (the alias and what it is of) and after
  // the type's line (the template's specializations, the other types the name means), each line ending in a line break.
  struct TypeNote
  {
    std::string before, after;
  };
  Decl* typeNamed(const std::string& name, std::string& error, TypeNote& note)
  {
    std::vector<Decl*> found = this->typesLookedUp(name, error);
    // (the program's own before a library's of its name)
    std::stable_sort(found.begin(), found.end(), [](const Decl* a, const Decl* b) { return (a->file && a->file->isLibrary) < (b->file && b->file->isLibrary); });
    std::string arguments = argumentsWritten(withoutWord(name));
    Decl* type = nullptr;
    for (Decl* d : found)
    {
      for (int hops = 0; d->kind == NodeKind::UsingAliasDecl && hops < 8; ++hops)
      {
        Type* t = static_cast<UsingAliasDecl*>(d)->type;
        Decl* target = t && t->kind == NodeKind::NamedType ? static_cast<NamedType*>(t)->resolved : nullptr;
        if (!target)
          break;
        std::string written = this->text(d, false);
        size_t equals = written.find(" = ");
        std::string of = equals == std::string::npos ? this->qualified(target) : written.substr(equals + 3);
        note.before += this->qualified(d) + " is an alias of " + of + " (" + this->place(d) + ")\n";
        arguments = argumentsWritten(of);
        d = target;
      }
      if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
      {
        type = d;
        break;
      }
      note.before.clear();
    }
    if (!type)
    {
      if (!found.empty())
        error = name + " is a " + this->server.kindWord(found[0]) + " (" + this->place(found[0]) + "), not a class, struct or enum";
      return nullptr;
    }
    // The classes of its name: its primary template and its specializations, each once.
    std::string own = this->qualified(type), inner;
    std::vector<Decl*> family, others;
    for (Decl* d : note.before.empty() ? found : this->lookup(own, inner))
      if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
        (this->qualified(d) == own ? family : others).push_back(d);
    std::vector<std::pair<Decl*, std::string>> specializations;
    Decl* primary = nullptr;
    for (Decl* d : family)
      if (std::string written = this->specializationArguments(d); !written.empty())
        specializations.push_back({d, written});
      else if (!primary)
        primary = d;
    Decl* chosen = primary ? primary : type;
    bool picked = false;
    for (const auto& [d, written] : specializations)
      if (!arguments.empty() && written == arguments)
        chosen = d, picked = true;
    // (arguments no specialization is written with are an instance's of the primary template)
    if (!picked && !specializations.empty())
    {
      note.after += "the primary template; its specializations (members " + own + specializations[0].second + " gives one's):\n";
      for (const auto& [d, written] : specializations)
        note.after += "  " + own + written + "  " + this->place(d) + "\n";
    }
    if (picked)
      note.after += "the specialization " + own + arguments + (primary ? " of the template at " + this->place(primary) : std::string()) + "\n";
    for (size_t k = 0; note.before.empty() && k < others.size() && k < 5; ++k)
      note.after += (k ? "  " : "also named " + withoutArguments(withoutWord(name)) + " (a qualified name gives its members):\n  ") + this->title(others[k]) +
                    "  " + this->place(others[k]) + "\n";
    Decl* defined = this->global().definitionOf(chosen);
    return defined ? defined : chosen;
  }

  static const char* accessWord(const Decl* member, const Decl* owner)
  {
    Access a = member->access;
    if (a == Access::Default)
      a = owner->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(owner)->keyword == Kw::class_ ? Access::Private : Access::Public;
    return a == Access::Private ? "private" : a == Access::Protected ? "protected" : "public";
  }

  // A member function's key among its class's and its bases': its name, parameters' count and const (an override
  // hides what it overrides in the bases' lists).
  std::string memberKey(const Decl* m)
  {
    std::string key = declarationName(m, *this->program.symbols);
    if (m->kind == NodeKind::FunctionDecl)
      key += "(" + std::to_string(static_cast<const FunctionDecl*>(m)->params.size()) + ((m->flags & DF_Const) ? ") const" : ")");
    return key;
  }

  // A members answer of more characters than this, of a class asked without what or filter, is its members' numbers.
  static constexpr size_t MEMBERS_LISTED = 4000;

  // what: empty for all of them, counted when they are many.
  std::string members(const std::string& name, const std::string& asked, bool inherited, const std::string& filter, std::string& error)
  {
    TypeNote note;
    Decl* type = this->typeNamed(name, error, note);
    if (!type)
      return std::string();
    std::string what = asked.empty() ? "all" : asked;
    std::string head = note.before + this->title(type) + this->specializationArguments(type) + this->basesOf(type) + "  " + this->place(type);
    if (!note.after.empty())
      head += "\n" + note.after.substr(0, note.after.size() - 1);
    std::string out;
    size_t counts[6] = {}; // (the groups', then the built-in ones)
    std::vector<ClassDecl*> chain;
    if (type->kind == NodeKind::ClassDecl)
      this->server.classesOf(this->global(), type, chain);
    std::set<std::string> seen;
    std::string wantFilter = lower(filter);
    static const char* names[5] = {"enumerators", "types", "fields", "methods", "friends"};
    // One class's (or enum's) members, in groups; from: a base's, which shows neither its private members nor what the
    // classes before it override.
    auto list = [&](Decl* owner, bool base)
    {
      bool isClass = owner->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(owner)->keyword == Kw::class_;
      std::vector<std::string> groups[5];
      std::vector<std::string> builtins;
      std::vector<Decl*> all;
      if (owner->kind == NodeKind::EnumDecl)
      {
        for (Decl* e : static_cast<EnumDecl*>(owner)->enumerators)
          all.push_back(e);
        for (Decl* m : static_cast<EnumDecl*>(owner)->members)
          all.push_back(m);
      }
      else
        for (Decl* m : static_cast<ClassDecl*>(owner)->members)
          all.push_back(m);
      for (Decl* m : all)
      {
        std::string own = declarationName(m, *this->program.symbols);
        // (nor the built-in `super`, which the class's line shows: its first base)
        if (own.empty() || own == "(anonymous)" || own.find("__kpp_") != std::string::npos || isImplicitSuper(m))
          continue;
        // (a friend class's declaration names a class declared elsewhere: not one of its types; a base's not listed)
        bool friendClass = m->kind == NodeKind::ClassDecl && (m->flags & DF_Friend);
        int group = friendClass ? 4 : m->kind == NodeKind::EnumeratorDecl ? 0
                  : m->kind == NodeKind::ClassDecl || m->kind == NodeKind::EnumDecl || m->kind == NodeKind::UsingAliasDecl ? 1
                  : m->kind == NodeKind::VariableDecl ? 2 : m->kind == NodeKind::FunctionDecl ? 3 : -1;
        if (group < 0 || (what == "fields" && group != 2) || (what == "methods" && group != 3) || (what == "types" && group != 1 && group != 0) ||
            (group == 4 && (what != "all" || base)))
          continue;
        if (!wantFilter.empty() && lower(own).find(wantFilter) == std::string::npos)
          continue;
        const char* access = accessWord(m, owner);
        if (base && strcmp(access, "private") == 0)
          continue;
        if ((m->flags & DF_Constructor) && base)
          continue;
        if (!seen.insert(this->memberKey(m)).second && base)
          continue;
        if (m->builtin || writtenByParser(m, owner))
        {
          builtins.push_back(own + (m->kind == NodeKind::FunctionDecl ? "()" : ""));
          continue;
        }
        std::string row = "  " + (hasTokens(m) ? std::to_string(this->lineOf(m->file, placeToken(m))) + " " : std::string());
        if (isClass && !friendClass)
          row += std::string(access) + " ";
        row += this->text(m, false);
        if (std::string c = this->comment(m); !c.empty())
          row += "  // " + firstLine(c);
        groups[group].push_back(row);
      }
      std::string part;
      counts[5] += builtins.size();
      for (int g = 0; g < 5; ++g)
        if (!groups[g].empty())
        {
          counts[g] += groups[g].size();
          part += "\n" + std::string(names[g]) + ":";
          for (const std::string& row : groups[g])
            part += "\n" + row;
        }
      if (!builtins.empty())
      {
        part += "\nbuilt in:";
        for (const std::string& b : builtins)
          part += " " + b;
      }
      return part;
    };
    out += list(type, false);
    if (inherited)
      for (size_t i = 1; i < chain.size(); ++i)
      {
        std::string part = list(chain[i], true);
        if (!part.empty())
          out += "\nfrom " + this->qualified(chain[i]) + " (" + this->place(chain[i]) + "):" + part;
      }
    std::string bases;
    if (!inherited && chain.size() > 1)
    {
      bases = "\nbases (inherited shows their members):";
      for (size_t i = 1; i < chain.size(); ++i)
        bases += (i == 1 ? " " : ", ") + this->qualified(chain[i]);
    }
    size_t listed = 0;
    for (size_t count : counts)
      listed += count;
    if (!listed && !filter.empty())
      out = "\nno " + std::string(what == "fields" ? "field" : what == "methods" ? "method" : what == "types" ? "type" : "member") + " of " +
            this->qualified(type) + (inherited && chain.size() > 1 ? " or its bases" : "") + " has " + filter + " in its name";
    else if (asked.empty() && filter.empty() && out.size() > MEMBERS_LISTED)
    {
      // (too many for one answer: their numbers, and how to ask for some)
      out = "\n" + std::to_string(listed) + " members" + (inherited && chain.size() > 1 ? ", its bases' among them" : "") + ", " +
            std::to_string(out.size()) + " characters listed: what gives one kind (fields, methods, types) or all of them (all), filter those "
            "whose names hold a text";
      for (int g = 0; g < 5; ++g)
        if (counts[g])
          out += "\n  " + std::string(names[g]) + ": " + std::to_string(counts[g]);
      if (counts[5])
        out += "\n  built in: " + std::to_string(counts[5]);
    }
    return head + out + bases + this->errorsNote();
  }

  // The places that write a declaration's name where the compiler resolved nothing: in code the cell does not compile
  // (inactive: an `if constexpr` branch, a `when`, inactiveTokens), or that it resolved no name in (a template no
  // instance uses, a name of a kind it does not record). Each file's, in order.
  struct Unresolved
  {
    const ParsedFile* file;
    uint32_t token;
    bool inactive;
  };
  std::vector<Unresolved> unresolvedNames(const std::vector<Decl*>& found)
  {
    std::vector<Unresolved> out;
    // (the declarations of one name: lookup's, whose names' symbol is one; none of a constructor, an operator)
    uint32_t symbol = UINT32_MAX;
    for (Decl* d : found)
      if (!(d->kind == NodeKind::FunctionDecl && (d->flags & (DF_Constructor | DF_Destructor | DF_Operator | DF_Conversion))))
        if ((symbol = symbolOf(d)) != UINT32_MAX)
          break;
    if (symbol == UINT32_MAX)
      return out;
    std::string spelling(this->program.symbols->name(symbol));
    // (the standard library's files only for a declaration of its own: a place there that resolved nothing is never a
    // use of the program's, and its code for other platforms, which no cell compiles, made the count the platform's)
    bool library = std::any_of(found.begin(), found.end(), [](const Decl* d) { return d->file && d->file->isLibrary; });
    for (const ParsedFile* f : this->program.files)
    {
      if (!f->tokens || f->isImported || f->path.empty() || f->path[0] == '<' || (f->isLibrary && !library))
        continue;
      const std::vector<Token>& tokens = *f->tokens;
      const std::vector<Occurrence>& list = this->server.occurrencesOf(f);
      std::vector<std::pair<uint32_t, uint32_t>> inactive;
      bool inactiveKnown = false;
      // By place: its first token, and whether any token there resolved (the parser's copies of a token stand at its
      // place: a fixture's class is the base and the constructor's initializer).
      std::map<size_t, std::pair<uint32_t, bool>> places;
      for (uint32_t t = 0; t < tokens.size(); ++t)
      {
        // (not a token the parser wrote with the name, which stands at another's place: a fixture's name as its text)
        if (!sameIdentifier(tokens[t], symbol) || f->text.compare(tokens[t].offset, spelling.size(), spelling) != 0)
          continue;
        auto it = std::lower_bound(list.begin(), list.end(), t, [](const Occurrence& o, uint32_t token) { return o.token < token; });
        auto [place, fresh] = places.emplace(tokens[t].offset, std::make_pair(t, false));
        place->second.second = place->second.second || (it != list.end() && it->token == t);
        (void)fresh;
      }
      for (const auto& [offset, place] : places)
      {
        if (place.second)
          continue;
        uint32_t t = place.first;
        if (!inactiveKnown)
        {
          inactive = this->server.inactiveTokens(*f);
          inactiveKnown = true;
        }
        bool off = std::any_of(inactive.begin(), inactive.end(), [&](const auto& r) { return t >= r.first && t < r.second; });
        out.push_back({f, t, off});
      }
    }
    return out;
  }

  // Whether a declaration's uses are reads and writes: a variable's, a data member's, a parameter's.
  static bool isVariable(const Decl* d) { return d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl; }

  // The declarations found, when access asks for reads or writes and each is a variable; else none, and why.
  bool accessFits(const std::vector<Decl*>& found, const std::string& tool, const std::string& access, std::string& error)
  {
    if (access.empty())
      return true;
    for (Decl* d : found)
      if (!isVariable(d))
      {
        error = tool + ": access is for a variable, a data member or a parameter, not " + this->title(d) + "  " + this->place(d);
        return false;
      }
    return true;
  }

  std::string references(const std::string& name, int64_t line, size_t limit, const std::string& access, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty() || !this->accessFits(found, "references", access, error))
      return std::string();
    if (found.size() > 8)
    {
      error = std::to_string(found.size()) + " declarations are named " + name + ": a qualified name or line picks one";
      for (Decl* d : found)
        error += "\n  " + this->title(d) + "  " + this->place(d);
      return std::string();
    }
    this->server.knowReferences(this->program);
    std::string out;
    size_t shownUses = 0;
    for (Decl* d : found)
    {
      std::vector<std::pair<const ParsedFile*, uint32_t>> uses = this->server.usesOf(this->program, d, false);
      // By file (as shown) and line: each line once, a write if any use on it writes, a read if any reads.
      struct Line
      {
        const ParsedFile* file;
        uint32_t token;
        bool reads = false, writes = false;
      };
      std::map<std::string, std::map<size_t, Line>> byFile;
      for (const auto& [f, token] : uses)
        if (f->tokens && !f->path.empty() && f->path[0] != '<')
        {
          Line& l = byFile[this->pathOf(f)].emplace(this->lineOf(f, token), Line{f, token}).first->second;
          (isVariable(d) && this->server.isWrite(f, token) ? l.writes : l.reads) = true;
        }
      size_t count = 0, writes = 0;
      for (auto& [path, lines] : byFile)
      {
        for (auto l = lines.begin(); l != lines.end();)
          if ((access == "write" && !l->second.writes) || (access == "read" && !l->second.reads))
            l = lines.erase(l);
          else
          {
            ++count;
            writes += l->second.writes;
            ++l;
          }
      }
      std::erase_if(byFile, [](const auto& file) { return file.second.empty(); });
      if (!out.empty())
        out += "\n";
      std::string what = access.empty() ? "use" : access;
      out += std::to_string(count) + " " + what + (count == 1 ? " of " : "s of ") + this->qualified(d);
      if (found.size() > 1)
        out += " (" + this->text(d, false) + ", " + this->place(d) + ")";
      out += " in " + std::to_string(byFile.size()) + (byFile.size() == 1 ? " file" : " files");
      if (access.empty() && isVariable(d) && count)
        out += " (" + std::to_string(writes) + (writes == 1 ? " write)" : " writes)");
      size_t left = 0;
      for (const auto& [path, lines] : byFile)
      {
        if (shownUses >= limit)
        {
          left += lines.size();
          continue;
        }
        out += "\n" + path;
        for (const auto& [at, use] : lines)
        {
          if (shownUses++ >= limit)
          {
            ++left;
            continue;
          }
          std::string kind = access.empty() && isVariable(d) ? (use.writes ? "write " : "read ") : "";
          out += "\n  " + std::to_string(at) + " " + kind + this->enclosing(use.file, use.token) + ": " + this->lineText(use.file, at);
        }
      }
      if (left)
        out += "\n... " + std::to_string(left) + " more (limit shows more)";
    }
    // (the name's: one list for its declarations; counted alone beside reads or writes, which none of them is known to be)
    std::vector<Unresolved> unresolved = this->unresolvedNames(found);
    if (!unresolved.empty() && !access.empty())
      out += "\nnote: " + nameParts(withoutWord(name)).back() + " appears in " + std::to_string(unresolved.size()) +
             (unresolved.size() == 1 ? " place" : " places") + " where the compiler resolved nothing, so neither a read nor a write (references "
             "without access lists " + (unresolved.size() == 1 ? "it)" : "them)");
    else if (!unresolved.empty())
    {
      out += "\nwhere " + nameParts(withoutWord(name)).back() + " appears and the compiler resolved nothing (" + std::to_string(unresolved.size()) + "):";
      size_t k = 0;
      for (const Unresolved& u : unresolved)
      {
        if (k++ == 50)
        {
          out += "\n  ... " + std::to_string(unresolved.size() - 50) + " more";
          break;
        }
        size_t at = this->lineOf(u.file, u.token);
        out += "\n  " + this->pathOf(u.file) + ":" + std::to_string(at) + (u.inactive ? " (not compiled in this cell)" : "") + ": " +
               this->lineText(u.file, at, 120);
      }
    }
    return out + this->errorsNote();
  }

  std::string callers(const std::string& name, int64_t line, size_t limit, const std::string& access, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty() || !this->accessFits(found, "callers", access, error))
      return std::string();
    this->server.knowReferences(this->program);
    // By function: its uses' count and its first use's place, in the order of those places; whether it writes.
    struct Caller
    {
      std::string path;
      size_t line;
      size_t uses;
      bool writes = false;
    };
    std::map<std::string, Caller> callers;
    std::set<std::pair<const ParsedFile*, uint32_t>> seen;
    bool variables = true;
    for (Decl* d : found)
    {
      variables = variables && isVariable(d);
      for (const auto& [f, token] : this->server.usesOf(this->program, d, false))
      {
        if (!f->tokens || f->path.empty() || f->path[0] == '<' || !seen.insert({f, token}).second)
          continue;
        bool writes = isVariable(d) && this->server.isWrite(f, token);
        if ((access == "write" && !writes) || (access == "read" && writes))
          continue;
        std::string function = this->enclosing(f, token);
        std::string path = this->pathOf(f);
        size_t at = this->lineOf(f, token);
        auto [it, fresh] = callers.emplace(function + "\n" + path, Caller{path, at, 0});
        ++it->second.uses;
        it->second.writes = it->second.writes || writes;
        if (!fresh && std::make_pair(path, at) < std::make_pair(it->second.path, it->second.line))
          it->second.path = path, it->second.line = at;
      }
    }
    std::vector<std::pair<std::string, const Caller*>> rows;
    for (const auto& [key, c] : callers)
      rows.push_back({key.substr(0, key.find('\n')), &c});
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b)
              { return std::tie(a.second->path, a.second->line, a.first) < std::tie(b.second->path, b.second->line, b.first); });
    std::string verb = access.empty() ? "use" : access;
    std::string out = std::to_string(rows.size()) + (rows.size() == 1 ? " function " + verb + "s " : " functions " + verb + " ") + this->named(found, name);
    size_t shown = std::min(rows.size(), limit);
    std::vector<FiledRow> filed;
    for (size_t k = 0; k < shown; ++k)
    {
      const Caller& c = *rows[k].second;
      std::string notes = c.uses > 1 ? std::to_string(c.uses) + " uses" : "";
      if (access.empty() && variables && c.writes)
        notes += notes.empty() ? "writes" : ", writes";
      filed.push_back({c.path, c.line, rows[k].first + (notes.empty() ? "" : "  (" + notes + ")"), std::string()});
    }
    if (!filed.empty())
      out += "\n" + byFile(filed);
    if (rows.size() > shown)
      out += "\n... " + std::to_string(rows.size() - shown) + " more (limit shows more)";
    if (size_t n = this->unresolvedNames(found).size())
      out += "\nnote: " + nameParts(withoutWord(name)).back() + " appears in " + std::to_string(n) + (n == 1 ? " place" : " places") +
             " where the compiler resolved nothing (references lists " + (n == 1 ? "it)" : "them)");
    return out + this->errorsNote();
  }

  // ---- tests ----

  // A function the parser wrote for a test or a generator (parseTest: the test's function, its fixture's class and
  // members, the body among them; parseGenerate: its class and members) as the test runner names it: the test's title
  // as an answer shows it (`test Stacking::Empty`, `generate Saves::EachSave`), its suite (empty outside one) and its
  // name. False for any other declaration.
  struct TestName
  {
    std::string title, suite, name;
    bool generator = false;
  };

  bool testNamed(Decl* d, TestName& out)
  {
    std::string raw = this->server.qualifiedNameShown(this->program, d);
    if (raw.find("__kpp_") == std::string::npos)
      return false;
    std::vector<std::string> parts;
    for (size_t from = 0;;)
    {
      size_t colons = raw.find("::", from);
      parts.push_back(raw.substr(from, colons == std::string::npos ? std::string::npos : colons - from));
      if (colons == std::string::npos)
        break;
      from = colons + 2;
    }
    std::string prefix;
    for (const std::string& part : parts)
    {
      prefix += (prefix.empty() ? "" : "::") + part;
      if (part.compare(0, 12, "__kpp_suite_") == 0)
        out.suite = part.substr(12);
      else if (part.find("_registered_") != std::string::npos)
        return false;
      else if (part.compare(0, 11, "__kpp_test_") == 0 || part.compare(0, 14, "__kpp_fixture_") == 0)
      {
        bool fixture = part[6] == 'f';
        out.name = writtenTestName(part.substr(fixture ? 14 : 11));
        out.title = shownName(fixture ? prefix + "::__kpp_body" : prefix);
        return true;
      }
      else if (part.compare(0, 16, "__kpp_generator_") == 0 || part.compare(0, 15, "__kpp_generate_") == 0)
      {
        // (the generator's class, or the function that builds it and runs its body)
        std::string suffix = part.substr(part[13] == 'o' ? 16 : 15);
        out.name = writtenTestName(suffix);
        out.title = shownName(prefix.substr(0, prefix.size() - part.size()) + "__kpp_generator_" + suffix + "::__kpp_generate");
        out.generator = true;
        return true;
      }
    }
    return false;
  }

  // The tags of the suites so named (`suite Vanilla tags vanilla`: the runner runs a tagged suite only under --tag), as
  // their heads write them.
  std::map<std::string, std::vector<std::string>> suiteTags;
  bool suiteTagsKnown = false;

  const std::vector<std::string>& tagsOf(const std::string& suite)
  {
    if (!this->suiteTagsKnown)
    {
      this->suiteTagsKnown = true;
      const SymbolTable& symbols = *this->program.symbols;
      for (const ParsedFile* f : this->program.files)
      {
        if (!f->tokens)
          continue;
        const std::vector<Token>& tokens = *f->tokens;
        auto word = [&](size_t k) { return k < tokens.size() && tokens[k].getKind() == TokenKind::Identifier ? std::string(symbols.name(tokens[k].id)) : std::string(); };
        for (const ParsedFile::TestSuite& s : f->testSuites)
        {
          std::vector<std::string>& tags = this->suiteTags[std::string(symbols.name(s.name))];
          // `suite Name [depends A, B] [tags t, u] {`
          size_t k = size_t(s.token) + 1;
          if (word(k) == "depends")
            do
              k += 2;
            while (k < tokens.size() && tokens[k].is(P::Comma));
          if (word(k) == "tags")
            do
            {
              if (std::string tag = word(++k); !tag.empty() && std::find(tags.begin(), tags.end(), tag) == tags.end())
                tags.push_back(tag);
              ++k;
            } while (k < tokens.size() && tokens[k].is(P::Comma));
        }
      }
    }
    static const std::vector<std::string> none;
    auto it = this->suiteTags.find(suite);
    return it == this->suiteTags.end() ? none : it->second;
  }

  // Every test of the program by its title (from its own declarations: a test's function, a fixture's class, a
  // generator's class): what a filter of the tests query's may select besides the tests it is for.
  std::map<std::string, TestName> programTests;
  bool programTestsKnown = false;

  const std::map<std::string, TestName>& knowTests()
  {
    if (this->programTestsKnown)
      return this->programTests;
    this->programTestsKnown = true;
    std::function<void(Span<Decl*>)> walk = [&](Span<Decl*> decls)
    {
      for (Decl* d : decls)
      {
        if (d->kind == NodeKind::NamespaceDecl)
        {
          walk(static_cast<NamespaceDecl*>(d)->decls);
          continue;
        }
        if (d->kind != NodeKind::FunctionDecl && d->kind != NodeKind::ClassDecl)
          continue;
        std::string own = declarationName(d, *this->program.symbols);
        if (own.compare(0, 6, "__kpp_") != 0 || own.find("_registered_") != std::string::npos)
          continue;
        if (TestName test; this->testNamed(d, test))
          this->programTests.emplace(test.title, test);
      }
    };
    for (const ParsedFile* f : this->program.files)
      if (f->tokens && !f->path.empty() && f->path[0] != '<' && !isGeneratedSource(f->path))
        walk(f->decls);
    return this->programTests;
  }

  // The name the test runner gives a test, which its --filter matches a part of: `Suite.Name`, `FILE > name` outside a
  // suite (here without its file, which no filter of the tests query's holds), a generator's tests' `Suite.Generator.`
  // and their own names.
  static std::string runnerName(const TestName& test)
  {
    return test.suite.empty() ? "> " + test.name : test.suite + "." + test.name + (test.generator ? "." : "");
  }

  // The tests whose code uses a declaration, or calls a function that does, at any depth (a use in a member's
  // initializer is its class's constructors'), stopping at a test, a fixture's test or a generator. A call of what a
  // virtual function overrides runs it only for some objects, so a test that reaches it only through such calls is
  // apart: of the game's tests, those that run its update loop reach every entity's update. Then the runner's
  // arguments that run them.
  std::string tests(const std::string& name, int64_t line, size_t limit, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    return this->testsReaching(found, this->named(found, name), name, limit, false);
  }

  // The tests that reach some declarations (target: what the answer calls them; name: as they were named, empty when by
  // none). themselves: a test among them is one of its tests (a changed test runs itself).
  std::string testsReaching(const std::vector<Decl*>& found, const std::string& target, const std::string& name, size_t limit, bool themselves)
  {
    this->server.knowReferences(this->program);
    GlobalScope& global = this->global();
    // Each declaration reached: the one it uses that reached it (null for those named), how many calls of virtual
    // functions stand between, and of those the nearest to what was named: the virtual function called and the override
    // that call runs.
    struct Step
    {
      Decl* by = nullptr;
      size_t virtualCalls = 0;
      Decl* virtualFunction = nullptr;
      Decl* runs = nullptr;
    };
    std::unordered_map<Decl*, Step> steps;
    // (breadth first, those with the fewest virtual calls first: a call through what a function overrides weighs 1)
    std::deque<std::pair<Decl*, size_t>> pending;
    for (Decl* d : found)
      if (Decl* c = this->server.canonical(global, d); steps.emplace(c, Step{}).second)
        pending.push_back({c, 0});
    struct Reached
    {
      TestName test;
      Decl* decl;
      size_t virtualCalls;
      std::string path;
      size_t line;
    };
    std::map<std::string, Reached> reached; // by title
    if (themselves)
      for (const auto& [d, step] : steps)
        if (TestName test; this->testNamed(d, test))
          reached.try_emplace(test.title, Reached{test, d, 0, this->pathOf(d->file), hasTokens(d) ? this->lineOf(d->file, placeToken(d)) : 0});
    size_t functions = 0;
    // The uses in a global's initializer, which runs before the tests (or takes a function to call later), with no
    // virtual call between: the first's place and what it uses (a type's name there builds nothing: not counted).
    size_t startupUses = 0;
    std::string startupPlace;
    Decl* startupUsed = nullptr;
    auto reach = [&](Decl* next, Decl* by, Decl* virtualFunction)
    {
      next = this->server.canonical(global, next);
      Step at = steps[by];
      Step step{by, at.virtualCalls + (virtualFunction ? 1 : 0), at.virtualFunction ? at.virtualFunction : virtualFunction,
                at.virtualFunction ? at.runs : virtualFunction ? by : nullptr};
      auto [it, added] = steps.try_emplace(next, step);
      if (!added)
      {
        if (it->second.virtualCalls <= step.virtualCalls)
          return;
        it->second = step;
      }
      if (TestName test; this->testNamed(next, test))
      {
        Reached r{test, next, step.virtualCalls, this->pathOf(next->file), hasTokens(next) ? this->lineOf(next->file, placeToken(next)) : 0};
        if (auto [known, fresh] = reached.try_emplace(r.test.title, r); !fresh && r.virtualCalls < known->second.virtualCalls)
          known->second = r;
        return;
      }
      functions += added;
      if (virtualFunction)
        pending.push_back({next, step.virtualCalls});
      else
        pending.push_front({next, step.virtualCalls});
    };
    while (!pending.empty())
    {
      auto [d, calls] = pending.front();
      pending.pop_front();
      if (steps[d].virtualCalls < calls)
        continue; // (reached again since, through fewer)
      // Its uses, and those of what it overrides, whose calls run it only for its class's objects.
      for (Decl* member : this->server.overrideFamily(this->program, d, Family::Upward))
        for (const auto& [f, token] : this->server.usesOf(this->program, member, false, Family::Alone))
        {
          if (!f->tokens || f->path.empty() || f->path[0] == '<' || isGeneratedSource(f->path))
            continue; // (the test runner's code calls what every test may)
          Decl* virtualFunction = member == d ? nullptr : member;
          if (FunctionDecl* function = enclosingFunction(f->decls, token))
          {
            reach(function, d, virtualFunction);
            continue;
          }
          Decl* type = enclosingType(this->program.global, f->decls, token, nullptr);
          if (!type)
          {
            if (!virtualFunction && steps[d].virtualCalls == 0 && d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl && !startupUses++)
              startupPlace = this->pathOf(f) + ":" + std::to_string(this->lineOf(f, token)), startupUsed = d;
            continue;
          }
          // (a member's initializer: what builds the class runs it)
          bool constructors = false;
          if (type->kind == NodeKind::ClassDecl)
            for (Decl* m : static_cast<ClassDecl*>(type)->members)
              if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
              {
                reach(m, d, virtualFunction);
                constructors = true;
              }
          if (!constructors)
            reach(type, d, virtualFunction);
        }
    }
    std::vector<const Reached*> direct, throughVirtual;
    for (const auto& [title, r] : reached)
      (r.virtualCalls ? throughVirtual : direct).push_back(&r);
    auto byPlace = [](const Reached* a, const Reached* b) { return std::tie(a->path, a->line, a->test.title) < std::tie(b->path, b->line, b->test.title); };
    std::sort(direct.begin(), direct.end(), byPlace);
    std::sort(throughVirtual.begin(), throughVirtual.end(), byPlace);
    auto counted = [](const std::vector<const Reached*>& rows)
    {
      size_t generators = 0;
      for (const Reached* r : rows)
        generators += r->test.generator;
      size_t tests = rows.size() - generators;
      std::string text = tests ? std::to_string(tests) + (tests == 1 ? " test" : " tests") : std::string();
      if (generators)
        text += (tests ? " and " : "") + std::to_string(generators) + (generators == 1 ? " generator" : " generators");
      return text;
    };
    std::string out;
    if (reached.empty())
      out = "no test reaches " + target +
            (functions ? "; " + std::to_string(functions) + (functions == 1 ? " function uses" : " functions use") + " it, at any depth" : std::string());
    else if (!direct.empty())
      out = counted(direct) + (direct.size() == 1 ? " reaches " : " reach ") + target +
            (throughVirtual.empty() ? std::string() : "; " + counted(throughVirtual) + " more only through calls of virtual functions");
    else
      out = counted(throughVirtual) + (throughVirtual.size() == 1 ? " reaches " : " reach ") + target +
            " only through calls of virtual functions, which run it only for some objects";
    // Each test, or when they are more than limit, their suites.
    auto list = [&](const std::vector<const Reached*>& rows, const std::string& lead = "by suite")
    {
      if (rows.size() > limit)
      {
        out += this->bySuite(rows, limit, lead);
        return;
      }
      for (const Reached* r : rows)
      {
        // The functions from the test to the declaration, the test's first.
        std::vector<std::string> chain;
        for (Decl* step = steps[r->decl].by; step && steps[step].by; step = steps[step].by)
          chain.push_back(this->qualified(step));
        if (chain.size() > 4)
          chain.erase(chain.begin() + 2, chain.end() - 1), chain.insert(chain.begin() + 2, "...");
        std::string through;
        for (const std::string& c : chain)
          through += (through.empty() ? "" : ", ") + c;
        const std::vector<std::string>& tags = this->tagsOf(r->test.suite);
        std::string notes = through.empty() ? "" : "through " + through;
        if (!tags.empty())
          notes += std::string(notes.empty() ? "" : "; ") + (tags.size() == 1 ? "tag " : "tags ") + tags[0] + (tags.size() > 1 ? ", ..." : "");
        out += "\n" + r->test.title + "  " + r->path + ":" + std::to_string(r->line) + (notes.empty() ? "" : "  (" + notes + ")");
      }
    };
    // Of tests too many to list, those whose own code, or a function of their suite's that they call, uses what was
    // named come first, with the runner's arguments that run them: they are the ones a change to it is checked by,
    // not the thousands that reach it through code every test runs (on the game, 7,463 tests reach
    // TrainStop::setPriority; the 7 that call it themselves were left to find with callers).
    std::vector<const Reached*> ownCode;
    if (direct.size() > limit)
    {
      std::vector<Decl*> named;
      for (Decl* d : found)
        if (Decl* c = this->server.canonical(global, d); std::find(named.begin(), named.end(), c) == named.end())
          named.push_back(c);
      std::set<std::string> users = this->testsUsing(named);
      for (const Reached* r : direct)
        if (users.count(r->test.title))
          ownCode.push_back(r);
    }
    if (!ownCode.empty() && ownCode.size() < direct.size())
    {
      bool one = ownCode.size() == 1;
      out += "\nof them, " + counted(ownCode) + (one ? " uses it in its own code or its suite's" : " use it in their own code or their suite's") + ", the first to run:";
      list(ownCode);
      out += this->runnerArguments(ownCode);
      list(direct, "all " + std::to_string(direct.size()) + " by suite");
    }
    else
      list(direct);
    if (!throughVirtual.empty())
    {
      // By the virtual call nearest to the declaration: the function called, and its override that reaches it.
      std::map<std::pair<Decl*, Decl*>, size_t> calls;
      for (const Reached* r : throughVirtual)
        ++calls[{steps[r->decl].virtualFunction, steps[r->decl].runs}];
      std::vector<std::pair<size_t, std::string>> rows;
      for (const auto& [call, count] : calls)
        rows.push_back({count, this->qualified(call.first) + " running " + this->qualified(call.second)});
      std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
      out += direct.empty() ? "\nthe virtual call nearest to it:"
                            : "\nthe " + std::to_string(throughVirtual.size()) + " more reach it through a call of a virtual function, which runs it only for some objects; the call nearest to it:";
      for (size_t k = 0; k < rows.size() && k < 5; ++k)
        out += std::string(k ? "; " : " ") + rows[k].second + " (" + std::to_string(rows[k].first) + (rows[k].first == 1 ? " test)" : " tests)");
      if (rows.size() > 5)
        out += "; " + std::to_string(rows.size() - 5) + " more";
    }
    // Code reached by every test that runs the game's loop runs for the objects there are: of the tests too many to
    // list and those through a virtual call, those whose code, or their suite's that they call, names the class of what
    // was named (a member's, a class itself), or one derived from it, are the likeliest to run it. Through a virtual
    // call, the class of the override it runs instead when that is the same object's (the class named, or one derived
    // from it: Entity::getPictureBox through SpiderVehicle's) or nothing was named in a class (a function's): not when
    // it is another's (TrainStop::setPriority through a Character's, which every test with a player has).
    std::vector<const Reached*> considered = direct.size() > limit ? direct : std::vector<const Reached*>();
    considered.insert(considered.end(), throughVirtual.begin(), throughVirtual.end());
    Decl* own = nullptr;
    if (Decl* d = this->server.canonical(global, found[0]); d->kind == NodeKind::ClassDecl)
      own = d;
    else if (Decl* cls = global.owningClass(d))
      own = this->server.canonical(global, cls);
    std::set<Decl*> ownFamily; // (own and the classes derived from it)
    if (own)
    {
      ownFamily.insert(own);
      for (ClassDecl* derived : this->server.derivedOf(this->program, own))
        ownFamily.insert(this->server.canonical(global, derived));
    }
    std::map<Decl*, std::set<std::string>> naming; // by class
    std::vector<const Reached*> likely;
    std::vector<std::string> classes;
    for (const Reached* r : considered)
    {
      Decl* cls = own;
      if (r->virtualCalls)
        if (Decl* runs = global.owningClass(steps[r->decl].runs))
          if (Decl* c = this->server.canonical(global, runs); !own || ownFamily.count(c))
            cls = c;
      if (!cls)
        continue;
      auto [known, fresh] = naming.try_emplace(cls);
      if (fresh)
        known->second = this->testsNaming(cls);
      if (!known->second.count(r->test.title))
        continue;
      likely.push_back(r);
      if (std::string shown = this->qualified(cls); std::find(classes.begin(), classes.end(), shown) == classes.end())
        classes.push_back(shown);
    }
    std::sort(likely.begin(), likely.end(), byPlace);
    if (!likely.empty())
    {
      std::string named;
      for (size_t k = 0; k < classes.size() && k < 3; ++k)
        named += (k ? ", " : "") + classes[k];
      if (classes.size() > 3)
        named += ", ...";
      out += "\nof the " + std::to_string(considered.size()) + (direct.size() > limit ? "" : " through a virtual call") + ", " + std::to_string(likely.size()) + (likely.size() == 1 ? " names " : " name ") + named +
             " in their code or their suite's, the likeliest to run it:";
      list(likely);
    }
    else if (direct.empty())
      list(throughVirtual);
    // The runner's arguments: for those listed one by one and the likeliest, else for all.
    std::vector<const Reached*> run = direct.size() > limit ? std::vector<const Reached*>() : direct;
    run.insert(run.end(), likely.begin(), likely.end());
    if (run.empty())
      run = direct.empty() ? throughVirtual : direct;
    if (!run.empty())
      out += this->runnerArguments(run);
    if (startupUses)
      out += "\nnote: " + (startupUses == 1 ? std::string("a global's initializer uses") : std::to_string(startupUses) + " globals' initializers use") +
             (startupUsed == this->server.canonical(global, found[0]) ? " it" : " what reaches it") + ", before the tests run (" +
             (startupUses == 1 ? "" : "the first: ") + this->qualified(startupUsed) + ", " + startupPlace + ")";
    if (size_t n = name.empty() ? 0 : this->unresolvedNames(found).size())
      out += "\nnote: " + nameParts(withoutWord(name)).back() + " appears in " + std::to_string(n) + (n == 1 ? " place" : " places") +
             " where the compiler resolved nothing (references lists " + (n == 1 ? "it)" : "them)");
    return out + this->errorsNote();
  }

  // The tests whose code names a class or one derived from it, or calls a function of their suite's that does.
  std::set<std::string> testsNaming(Decl* cls)
  {
    std::vector<Decl*> classes{cls};
    for (ClassDecl* derived : this->server.derivedOf(this->program, cls))
      classes.push_back(this->server.canonical(this->global(), derived));
    return this->testsUsing(classes);
  }

  // The tests whose code uses one of decls (canonical declarations), or calls a function of their suite's that does.
  std::set<std::string> testsUsing(const std::vector<Decl*>& decls)
  {
    std::set<std::string> titles;
    std::set<Decl*> helpers;
    for (Decl* c : decls)
      for (const auto& [f, token] : this->server.usesOf(this->program, c, false, Family::Alone))
      {
        if (!f->tokens || f->path.empty() || f->path[0] == '<' || isGeneratedSource(f->path))
          continue;
        FunctionDecl* function = enclosingFunction(f->decls, token);
        if (!function)
          continue;
        Decl* user = this->server.canonical(this->global(), function);
        if (TestName test; this->testNamed(user, test))
          titles.insert(test.title);
        else if (this->server.qualifiedNameShown(this->program, user).find("__kpp_suite_") != std::string::npos)
          helpers.insert(user);
      }
    for (Decl* helper : helpers)
      for (const auto& [f, token] : this->server.usesOf(this->program, helper, false, Family::Alone))
        if (FunctionDecl* function = f->tokens ? enclosingFunction(f->decls, token) : nullptr)
          if (TestName test; this->testNamed(this->server.canonical(this->global(), function), test))
            titles.insert(test.title);
    return titles;
  }

  // Tests too many to list, by suite: each suite's count of them and of its tests, the most first, and those outside
  // suites.
  template<class Reached>
  std::string bySuite(const std::vector<const Reached*>& chosen, size_t limit, const std::string& lead = "by suite")
  {
    std::map<std::string, size_t> suiteTests, counts;
    for (const auto& [title, test] : this->knowTests())
      ++suiteTests[test.suite];
    for (const Reached* r : chosen)
      ++counts[r->test.suite];
    std::vector<std::pair<size_t, std::string>> rows;
    for (const auto& [suite, count] : counts)
      if (!suite.empty())
        rows.push_back({count, suite});
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
    std::string out = "\n" + lead + ", of their tests (" + std::to_string(rows.size()) + (rows.size() == 1 ? " suite" : " suites") + "):";
    size_t shown = std::min(rows.size(), std::max<size_t>(limit / 5, 1)); // (a suite's row says more than a test's)
    for (size_t k = 0; k < shown; ++k)
      out += std::string(k ? ", " : " ") + rows[k].second + " " + std::to_string(rows[k].first) + " of " + std::to_string(suiteTests[rows[k].second]);
    if (rows.size() > shown)
      out += ", ... " + std::to_string(rows.size() - shown) + " more (limit shows more)";
    if (size_t outside = counts.count("") ? counts[""] : 0)
      out += "\noutside suites: " + std::to_string(outside) + " of " + std::to_string(suiteTests[""]) + " tests";
    return out;
  }

  // The test runner's arguments that run these tests: a --filter of each one's name, or of its suite's when it takes
  // the whole suite; a run for the untagged suites and one for each tag (a run takes the untagged suites, or those
  // tagged so). A filter matches a part of a name (`Combinator.` would take ArithmeticCombinator's tests), so a suite's
  // filter that takes others' tests is its tests' filters instead, and the tests the filters take besides are named.
  template<class Reached>
  std::string runnerArguments(const std::vector<const Reached*>& chosen)
  {
    const std::map<std::string, TestName>& all = this->knowTests();
    std::map<std::string, size_t> suiteTests, suiteChosen;
    for (const auto& [title, test] : all)
      if (!test.suite.empty())
        ++suiteTests[test.suite];
    std::set<std::string> titles;
    for (const Reached* r : chosen)
    {
      titles.insert(r->test.title);
      if (!r->test.suite.empty())
        ++suiteChosen[r->test.suite];
    }
    auto runOf = [&](const TestName& test)
    {
      const std::vector<std::string>& tags = this->tagsOf(test.suite);
      return tags.empty() ? std::string() : tags[0];
    };
    // The tests a run's filter takes that are not chosen (a run of a tag takes the suites tagged so, among others).
    auto takesBesides = [&](const std::string& tag, const std::string& filter, std::vector<std::string>* names)
    {
      bool any = false;
      for (const auto& [title, test] : all)
      {
        if (titles.count(title))
          continue;
        const std::vector<std::string>& tags = this->tagsOf(test.suite);
        if (tag.empty() ? !tags.empty() : std::find(tags.begin(), tags.end(), tag) == tags.end())
          continue;
        if (runnerName(test).find(filter) == std::string::npos)
          continue;
        any = true;
        if (!names)
          break;
        if (std::find(names->begin(), names->end(), title) == names->end())
          names->push_back(title);
      }
      return any;
    };
    std::map<std::string, bool> wholeSuite;
    std::map<std::string, std::vector<std::string>> runs; // by tag, "" the untagged
    for (const Reached* r : chosen)
    {
      const TestName& test = r->test;
      std::string tag = runOf(test), filter = runnerName(test);
      if (!test.suite.empty() && suiteTests[test.suite] > 1 && suiteChosen[test.suite] >= suiteTests[test.suite])
      {
        auto [known, fresh] = wholeSuite.try_emplace(test.suite, false);
        if (fresh)
          known->second = !takesBesides(tag, test.suite + ".", nullptr);
        if (known->second)
          filter = test.suite + ".";
      }
      std::vector<std::string>& run = runs[tag];
      if (std::find(run.begin(), run.end(), filter) == run.end())
        run.push_back(filter);
    }
    // Each run's arguments: those of a tag's in as many command lines as they need, at most 4 (cmd.exe takes 8,191
    // characters); else their suites whole, more tests than they are and fewer than all; else all.
    std::vector<std::string> lines;
    std::vector<std::string> besides;
    for (auto& [tag, filters] : runs)
    {
      auto split = [&](const std::vector<std::string>& these)
      {
        std::vector<std::string> parts{std::string()};
        for (const std::string& filter : these)
        {
          std::string argument = "--filter " + (filter.find(' ') == std::string::npos ? filter : "\"" + filter + "\"");
          if (!parts.back().empty() && parts.back().size() + argument.size() > 7900)
            parts.push_back(std::string());
          parts.back() += (parts.back().empty() ? (tag.empty() ? "" : "--tag " + tag + " ") : " ") + argument;
        }
        return parts;
      };
      std::vector<std::string> parts = split(filters);
      if (parts.size() > 4)
      {
        std::vector<std::string> suites;
        for (const Reached* r : chosen)
          if (std::string filter = r->test.suite.empty() ? runnerName(r->test) : r->test.suite + "."; runOf(r->test) == tag && std::find(suites.begin(), suites.end(), filter) == suites.end())
            suites.push_back(filter);
        filters = suites;
        parts = split(filters);
      }
      if (parts.size() > 4)
      {
        lines.push_back((tag.empty() ? "" : "--tag " + tag + ": ") + std::to_string(filters.size()) + " filters, more than 4 command lines hold: run them all");
        continue;
      }
      lines.insert(lines.end(), parts.begin(), parts.end());
      for (const std::string& filter : filters)
        takesBesides(tag, filter, &besides);
    }
    std::string out = "\nthe runner's arguments that run them";
    if (lines.size() == 1)
      out += ": " + lines[0];
    else
    {
      out += ", in " + std::to_string(lines.size()) + " runs:";
      for (const std::string& line : lines)
        out += "\n  " + line;
    }
    if (!besides.empty())
    {
      out += "\nnote: a filter matches a part of a name, so they run " + std::to_string(besides.size()) + (besides.size() == 1 ? " test" : " tests") + " besides: ";
      for (size_t k = 0; k < besides.size() && k < 5; ++k)
        out += (k ? ", " : "") + besides[k];
      if (besides.size() > 5)
        out += ", ...";
    }
    return out;
  }

  // ---- rename ----

  // Renames a declaration in the files themselves, as the language server's rename edits them (Server::renameEdits):
  // every file written once each is as the program was checked, else none. The places changed, by file.
  std::string rename(const std::string& name, const std::string& to, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    std::vector<Decl*> targets;
    for (Decl* d : found)
      if (Decl* c = this->server.renameTarget(this->global(), d); std::find(targets.begin(), targets.end(), c) == targets.end())
        targets.push_back(c);
    if (targets.size() > 1)
    {
      error = std::to_string(targets.size()) + " declarations are named " + name + ": --line picks one";
      for (Decl* d : targets)
        error += "\n  " + std::string(this->server.kindWord(d)) + " " + this->qualified(d) + "  " + this->place(d);
      return std::string();
    }
    Decl* target = targets[0];
    Server::FileEdits edits;
    if (error = this->server.renameEdits(this->program, target, to, edits); !error.empty())
    {
      // (a place in it as answers write places: from the project's folder)
      for (const ParsedFile* f : this->program.files)
        if (size_t at = f->path.empty() ? std::string::npos : error.find(f->path + ":"); at != std::string::npos)
          error.replace(at, f->path.size(), this->pathOf(f));
      return std::string();
    }
    std::vector<std::pair<fs::path, std::string>> texts;
    std::vector<std::pair<std::string, std::vector<size_t>>> longLines; // by file
    std::string out;
    size_t uses = 0, removed = 0;
    for (const auto& [f, list] : edits)
    {
      std::error_code ec;
      fs::path path = fs::absolute(fs::path(f->path), ec);
      std::string text;
      if (!readFile(path, text) || text != f->text)
      {
        error = this->pathOf(f) + " changed since the program was checked: nothing renamed (ask again)";
        return std::string();
      }
      std::vector<Server::TextEdit> fromTheEnd = list;
      std::sort(fromTheEnd.begin(), fromTheEnd.end(), [](const Server::TextEdit& a, const Server::TextEdit& b) { return a.from > b.from; });
      std::vector<size_t> lines;
      for (const Server::TextEdit& e : fromTheEnd)
      {
        text.replace(e.from, e.to - e.from, e.text);
        (e.text.empty() ? removed : uses) += 1;
        if (size_t at = this->server.startsOf(f).line(e.from); std::find(lines.begin(), lines.end(), at) == lines.end())
          lines.push_back(at);
      }
      std::sort(lines.begin(), lines.end());
      out += "\n" + this->pathOf(f) + ":";
      for (size_t k = 0; k < lines.size(); ++k)
        out += (k ? ", " : " ") + std::to_string(lines[k]);
      // The lines it made longer than the style's 130 characters (code-style.md), numbered as the file is written, for
      // whoever asked to wrap (on the game, TrainStop::controlBehavior to stopControlBehavior made two lines of 127 and
      // 130 characters 139 and 142). A line that was longer already is not one of them.
      std::vector<size_t> longer;
      ptrdiff_t shift = 0;
      size_t scanned = 0, lineNumber = 1;
      for (auto e = fromTheEnd.rbegin(); e != fromTheEnd.rend(); ++e)
      {
        size_t at = size_t(ptrdiff_t(e->from) + shift);
        shift += ptrdiff_t(e->text.size()) - ptrdiff_t(e->to - e->from);
        if (e->text.empty())
          continue; // (a declaration removed: whole lines)
        lineNumber += size_t(std::count(text.begin() + ptrdiff_t(scanned), text.begin() + ptrdiff_t(at), '\n'));
        scanned = at;
        if (lineWidth(text, at) > MAX_LINE && lineWidth(f->text, e->from) <= MAX_LINE && (longer.empty() || longer.back() != lineNumber))
          longer.push_back(lineNumber);
      }
      if (!longer.empty())
        longLines.push_back({this->pathOf(f), std::move(longer)});
      texts.push_back({path, std::move(text)});
    }
    for (const auto& [path, text] : texts)
    {
      if (!writeText(path, text))
      {
        error = "could not write " + path.generic_string() + (&path == &texts.front().first ? ": nothing renamed" : ": the files before it are renamed, it and those after are not");
        return std::string();
      }
    }
    // (a class's file is named after it, kpp's style: the file keeps its name)
    std::string note;
    if ((target->kind == NodeKind::ClassDecl || target->kind == NodeKind::EnumDecl) && hasTokens(target) &&
        fs::path(target->file->path).stem().string() == declarationName(target, *this->program.symbols))
      note = "\nnote: " + this->pathOf(target->file) + " is named after it and keeps its name: rename the file too";
    size_t longCount = 0;
    for (const auto& [file, numbers] : longLines)
      longCount += numbers.size();
    if (longCount)
    {
      note += "\nnote: " + std::to_string(longCount) + (longCount == 1 ? " line is" : " lines are") + " now longer than " + std::to_string(MAX_LINE) +
              " characters, the style's limit:";
      size_t shown = 0;
      for (const auto& [file, numbers] : longLines)
      {
        if (shown == 20)
          break;
        note += std::string(shown ? "; " : " ") + file + ":";
        for (size_t k = 0; k < numbers.size() && shown < 20; ++k, ++shown)
          note += (k ? ", " : "") + std::to_string(numbers[k]);
      }
      if (longCount > shown)
        note += "; ... " + std::to_string(longCount - shown) + " more";
    }
    return "renamed " + this->qualified(target) + " to " + to + (removed ? " (merged into the member so named: its declarations removed)" : "") + ": " +
           std::to_string(uses) + (uses == 1 ? " place" : " places") + " in " + std::to_string(edits.size()) + (edits.size() == 1 ? " file, at its lines:" : " files, at their lines:") +
           out + note;
  }

  // The first line of the comment right above a line (its `//` lines, a `/* */` block), else line itself.
  size_t commentStart(const ParsedFile* f, size_t line)
  {
    const LineStarts& starts = this->server.startsOf(f);
    size_t first = line;
    bool inBlock = false;
    while (first > 1)
    {
      std::string above = this->lineText(f, first - 1, 100000);
      if (above.empty())
        break;
      bool endsBlock = above.size() >= 2 && above.compare(above.size() - 2, 2, "*/") == 0;
      if (inBlock || endsBlock)
      {
        --first;
        inBlock = above.compare(0, 2, "/*") != 0;
        continue;
      }
      if (above.compare(0, 2, "//") != 0)
        break;
      --first;
    }
    (void)starts;
    return first;
  }

  // ---- a class's overview ----

  // A class or enum of more lines than this is an overview in body (without full), of which a nested class or enum still
  // more than NESTED_LINES lines when folded so is folded whole, and a data member of more than FIELD_LINES lines is its
  // first line.
  static constexpr size_t OVERVIEW_LINES = 60, NESTED_LINES = 30, FIELD_LINES = 3;

  // Lines of a file an overview shows as one line: first to last, and that line.
  struct Fold
  {
    size_t first = 0, last = 0;
    std::string shown;
  };

  // The fold of a declaration's lines from the one of token head, the last token shown, to the one of token last: head's
  // line as written to head's end, then what and the number of lines. False when that is one line, which shows no fewer.
  bool foldOf(const ParsedFile* f, uint32_t head, uint32_t last, const char* what, Fold& out)
  {
    size_t first = this->lineOf(f, head), end = this->lineOf(f, last);
    if (first >= end)
      return false;
    const Token& h = (*f->tokens)[head];
    size_t from = this->server.startsOf(f)[first - 1];
    out = {first, end, std::string(f->text.substr(from, h.offset + h.length - from)) + " " + what + "  " + std::to_string(end - first + 1) + " lines"};
    return true;
  }

  // The folds of an overview of a class's or an enum's members, each one line: each member function written over several
  // lines, from its signature's last line (its body, from its constructor's initializers' `:`, else its `{`, `{ ... }`);
  // each data member of more than FIELD_LINES lines (`...`); each nested class or enum as its own overview, else whole
  // when that is still more than NESTED_LINES lines.
  void foldMembers(const Decl* owner, std::vector<Fold>& folds)
  {
    const ParsedFile* f = owner->file;
    const std::vector<Token>& tokens = *f->tokens;
    Span<Decl*> members = owner->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(owner)->members : static_cast<const EnumDecl*>(owner)->members;
    auto opens = [&](uint32_t t) { return tokens[t].is(P::LParen) || tokens[t].is(P::LBracket) || tokens[t].is(P::LBrace); };
    auto closes = [&](uint32_t t) { return tokens[t].is(P::RParen) || tokens[t].is(P::RBracket) || tokens[t].is(P::RBrace); };
    for (Decl* m : members)
    {
      if (m->file != f || !hasTokens(m) || writtenByParser(m, owner) || isImplicitSuper(m) || m->endToken <= m->token || m->endToken > tokens.size())
        continue;
      Fold fold;
      if (m->kind == NodeKind::FunctionDecl)
      {
        const FunctionDecl* fn = static_cast<const FunctionDecl*>(m);
        if (!fn->body || fn->body->token >= fn->endToken || !tokens[fn->body->token].is(P::LBrace))
          continue;
        uint32_t open = fn->body->token;
        // (a constructor's: from the `:` before its initializers)
        int depth = 0;
        for (uint32_t t = open; !fn->ctorInits.empty() && t-- > fn->token;)
          if (closes(t))
            ++depth;
          else if (opens(t))
            --depth;
          else if (depth == 0 && tokens[t].is(P::Colon))
          {
            open = t;
            break;
          }
        if (open > fn->token && this->foldOf(f, open - 1, fn->endToken - 1, tokens[open].is(P::Colon) ? ": ... { ... }" : "{ ... }", fold))
          folds.push_back(fold);
      }
      else if (m->kind == NodeKind::ClassDecl || m->kind == NodeKind::EnumDecl)
      {
        uint32_t open = UINT32_MAX, close = UINT32_MAX;
        for (uint32_t t = placeToken(m); t < m->endToken; ++t)
          if (tokens[t].is(P::LBrace))
          {
            open = t;
            break;
          }
        for (uint32_t t = m->endToken; open != UINT32_MAX && t-- > open;)
          if (tokens[t].is(P::RBrace))
          {
            close = t;
            break;
          }
        if (open == UINT32_MAX || close == UINT32_MAX)
          continue;
        std::vector<Fold> inner;
        this->foldMembers(m, inner);
        size_t lines = this->lineOf(f, close) - this->lineOf(f, this->server.prefixedStart(this->program, tokens, m)) + 1;
        for (const Fold& x : inner)
          lines -= x.last - x.first; // (each leaves a line)
        if (lines <= NESTED_LINES)
          folds.insert(folds.end(), inner.begin(), inner.end());
        else if (open > m->token && this->foldOf(f, open - 1, close, "{ ... }", fold))
          folds.push_back(fold);
      }
      else if (m->kind == NodeKind::VariableDecl)
      {
        // (to the end of its declarator, initializerOf's: its endToken is its name's)
        uint32_t name = declarationNameToken(m), end = name;
        if (name == UINT32_MAX)
          continue;
        for (int depth = 0; end + 1 < tokens.size(); ++end)
        {
          uint32_t t = end + 1;
          if (opens(t))
            ++depth;
          else if (closes(t) && --depth < 0)
            break;
          else if (depth == 0 && (tokens[t].is(P::Comma) || tokens[t].is(P::Semi)))
            break;
        }
        size_t first = this->lineOf(f, this->server.prefixedStart(this->program, tokens, m)), last = this->lineOf(f, end);
        if (last - first + 1 > FIELD_LINES)
          folds.push_back({first, last, this->rawLine(f, first) + " ...  " + std::to_string(last - first + 1) + " lines"});
      }
    }
  }

  std::string body(const std::string& name, int64_t line, size_t limit, bool full, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    std::string out;
    size_t shown = std::min<size_t>(found.size(), 4);
    for (size_t k = 0; k < shown; ++k)
    {
      Decl* d = found[k];
      if (d->kind == NodeKind::NamespaceDecl)
      {
        out += (k ? "\n" : "") + std::string("namespace ") + this->qualified(d) + " is written in many places: outline gives a file's declarations";
        continue;
      }
      Decl* defined = this->global().definitionOf(d);
      Decl* shownDecl = defined && hasTokens(defined) ? defined : d;
      if (!hasTokens(shownDecl))
      {
        out += (k ? "\n" : "") + this->title(d) + " is built in: " + this->text(d, false);
        continue;
      }
      const ParsedFile* f = shownDecl->file;
      size_t firstLine = 0, lastLine = 0;
      this->linesOf(shownDecl, firstLine, lastLine);
      size_t from = this->commentStart(f, firstLine);
      out += (k ? "\n" : "") + this->title(d) + "  " + this->pathOf(f) + ":" + std::to_string(firstLine) +
             (lastLine != firstLine ? "-" + std::to_string(lastLine) : std::string());
      // (a member defined outside its class: the comment of its declaration in the class)
      if (from == firstLine && shownDecl != d)
        if (std::string c = this->server.docComment(this->program, d); !c.empty())
          out += commentLines(c, "");
      out += this->numberedLines(shownDecl, from, firstLine, lastLine, limit, full);
    }
    if (found.size() > shown)
      out += "\n... " + std::to_string(found.size() - shown) + " more declarations so named: line picks one";
    return out + this->errorsNote();
  }

  // The lines a declaration is written on: from what is written before its first token (a template's header) to its
  // end.
  void linesOf(const Decl* d, size_t& firstLine, size_t& lastLine)
  {
    const ParsedFile* f = d->file;
    const std::vector<Token>& tokens = *f->tokens;
    uint32_t start = this->server.prefixedStart(this->program, tokens, d);
    uint32_t last = std::min<uint32_t>(std::max(d->endToken, d->token + 1), uint32_t(tokens.size())) - 1;
    // (a variable's declaration to its `;`: its endToken is its declarator's)
    if (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::EnumeratorDecl)
      for (uint32_t t = last; t < tokens.size() && t < last + 4096; ++t)
        if (tokens[t].is(P::Semi) || tokens[t].is(P::RBrace) || (d->kind == NodeKind::EnumeratorDecl && tokens[t].is(P::Comma)))
        {
          last = tokens[t].is(P::RBrace) ? t - 1 : t;
          break;
        }
    firstLine = this->lineOf(f, start);
    lastLine = this->lineOf(f, last);
  }

  // A declaration's lines from `from` (its comment's first) with their numbers, at most limit; a class or enum of more
  // than OVERVIEW_LINES lines as an overview unless full, its longer functions and nested types each one line
  // `{ ... }  N lines`; with a cut, those of its whole text the cut keeps.
  std::string numberedLines(const Decl* shownDecl, size_t from, size_t firstLine, size_t lastLine, size_t limit, bool full)
  {
    const ParsedFile* f = shownDecl->file;
    if (this->cut.any())
      return this->cutLines(f, from, lastLine, limit);
    std::string out;
    std::vector<Fold> folds;
    if (!full && (shownDecl->kind == NodeKind::ClassDecl || shownDecl->kind == NodeKind::EnumDecl) && lastLine - firstLine + 1 > OVERVIEW_LINES)
      this->foldMembers(shownDecl, folds);
    std::sort(folds.begin(), folds.end(), [](const Fold& a, const Fold& b) { return a.first < b.first; });
    // (numbers are a tenth of the tokens: only the first line, every tenth, each fold's first-last and the line after it
    // have one, enough to count to any line)
    std::vector<std::string> lines;
    size_t next = 0;
    bool afterFold = false;
    for (size_t at = from; at <= lastLine;)
    {
      while (next < folds.size() && folds[next].first < at)
        ++next;
      if (next < folds.size() && folds[next].first == at)
      {
        lines.push_back(std::to_string(at) + "-" + std::to_string(folds[next].last) + " " + folds[next].shown);
        at = folds[next].last + 1;
        afterFold = true;
        continue;
      }
      lines.push_back((at == from || at % 10 == 0 || afterFold ? std::to_string(at) + " " : std::string()) + this->rawLine(f, at));
      afterFold = false;
      ++at;
    }
    for (size_t i = 0; i < lines.size() && i < limit; ++i)
      out += "\n" + lines[i];
    if (lines.size() > limit)
      out += "\n... " + std::to_string(lines.size() - limit) + " more lines (limit shows more)";
    if (!folds.empty())
      out += "\nnote: an overview (more than " + std::to_string(OVERVIEW_LINES) + " lines): body " + this->qualified(const_cast<Decl*>(shownDecl)) +
             "::NAME shows a member folded above (NAME:LINE, a line of it, picks one of several so named); full shows the whole text";
    return out;
  }

  // The lines from to last the cut keeps, with their numbers, at most limit; `...` for each gap between them.
  std::string cutLines(const ParsedFile* f, size_t from, size_t lastLine, size_t limit)
  {
    size_t first = std::max(from, this->cut.first), last = std::min(lastLine, this->cut.last);
    if (first > last)
      return "\nnone of its lines is in " + lineRange(this->cut.first, this->cut.last) + ": it is on line" + (lastLine == from ? " " : "s ") +
             lineRange(from, lastLine);
    std::vector<bool> kept(last - first + 1, !this->cut.matching);
    size_t matched = 0;
    if (this->cut.matching)
      for (size_t at = first; at <= last; ++at)
        if (std::string text = this->rawLine(f, at); std::regex_search(text, this->cut.match))
        {
          ++matched;
          size_t around = this->cut.context;
          for (size_t k = at - std::min(around, at - first); k <= std::min(last, at + around); ++k)
            kept[k - first] = true;
        }
    if (this->cut.matching && !matched)
      return last == first ? std::string("\nits line does not match") : "\nnone of its " + std::to_string(last - first + 1) + " lines matches";
    std::string out;
    size_t shown = 0, more = 0;
    for (size_t at = first; at <= last; ++at)
    {
      if (!kept[at - first])
        continue;
      if (shown == limit)
      {
        ++more;
        continue;
      }
      if (shown && !kept[at - first - 1])
        out += "\n...";
      out += "\n" + std::to_string(at) + " " + this->rawLine(f, at);
      ++shown;
    }
    if (more)
      out += "\n... " + std::to_string(more) + " more lines (limit shows more)";
    return out;
  }

  // A file's line as it is (without its line break).
  std::string rawLine(const ParsedFile* f, size_t line)
  {
    const LineStarts& starts = this->server.startsOf(f);
    size_t from = starts[line - 1], to = line < starts.size() ? starts[line] : f->text.size();
    while (to > from && (f->text[to - 1] == '\n' || f->text[to - 1] == '\r'))
      --to;
    return std::string(f->text.substr(from, to - from));
  }

  std::string implementations(const std::string& name, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    std::string out;
    for (Decl* d : found)
    {
      if (!out.empty())
        out += "\n";
      Decl* cls = d->kind == NodeKind::ClassDecl ? d : nullptr;
      if (d->kind == NodeKind::UsingAliasDecl)
        if (Type* t = static_cast<UsingAliasDecl*>(d)->type; t && t->kind == NodeKind::NamedType)
          if (Decl* target = static_cast<NamedType*>(t)->resolved; target && target->kind == NodeKind::ClassDecl)
            cls = target;
      if (cls)
      {
        std::vector<ClassDecl*> derived = this->server.derivedOf(this->program, cls);
        out += std::to_string(derived.size()) + (derived.size() == 1 ? " class derives from " : " classes derive from ") + this->qualified(cls) +
               (derived.empty() ? "" : ", at every depth:");
        for (ClassDecl* x : derived)
          out += "\n" + this->title(x) + this->basesOf(x) + "  " + this->place(x);
        continue;
      }
      Decl* owner = d->kind == NodeKind::FunctionDecl ? this->global().owningClass(d) : nullptr;
      if (!owner || (d->flags & (DF_Constructor | DF_Static)))
      {
        out += this->qualified(d) + " is a " + this->server.kindWord(d) + ": only a class and a virtual member function have implementations";
        continue;
      }
      std::vector<std::string> rows;
      for (ClassDecl* x : this->server.derivedOf(this->program, this->server.canonical(this->global(), owner)))
        for (Decl* m : x->members)
          if (m->kind == NodeKind::FunctionDecl && this->server.sameVirtualFunction(this->global(), static_cast<FunctionDecl*>(d), static_cast<FunctionDecl*>(m)))
          {
            Decl* defined = this->global().definitionOf(m);
            rows.push_back(this->qualified(m) + "  " + this->place(defined && hasTokens(defined) ? defined : m));
          }
      bool isVirtual = (d->flags & (DF_Virtual | DF_Override)) || this->server.overrideFamily(this->program, d).size() > 1;
      out += std::to_string(rows.size()) + (rows.size() == 1 ? " override of " : " overrides of ") + this->qualified(d) +
             (found.size() > 1 ? " (" + this->text(d, false) + ", " + this->place(d) + ")" : std::string()) +
             (isVirtual ? "" : ": not virtual (a function of its name in a derived class hides it)") + (rows.empty() || !isVirtual ? "" : ":");
      for (const std::string& row : rows)
        out += "\n" + row;
    }
    return out + this->errorsNote();
  }

  // depth: the declarations nested that deep or less (a namespace's as deep as itself), -1 all.
  std::string outline(const std::string& path, int64_t depth, std::string& error)
  {
    const ParsedFile* file = this->fileNamed(path, error);
    if (!file)
      return std::string();
    return this->outlineOf(file, this->pathOf(file), depth);
  }

  // A file's outline (outline's answer), headed by the file as shown.
  std::string outlineOf(const ParsedFile* file, const std::string& shownPath, int64_t depth)
  {
    std::string out;
    size_t count = 0, shownCount = 0;
    // level: how deep decls are nested. It gives the number of declarations in them, which are written when no deeper than depth.
    std::function<size_t(Span<Decl*>, const std::string&, const Decl*, int64_t)> walk = [&](Span<Decl*> decls, const std::string& indent, const Decl* owner, int64_t level) -> size_t
    {
      size_t inside = 0;
      bool written = depth < 0 || level <= depth;
      for (Decl* d : decls)
      {
        if (d->file != file || !this->server.symbolKind(d) || d->builtin || writtenByParser(d, owner))
          continue;
        std::string own = declarationName(d, *this->program.symbols);
        if (own.empty())
          continue;
        if (hidden(d, own) || isImplicitSuper(d))
        {
          // (a fixture's or a generator's class: the test is its body)
          if (d->kind == NodeKind::ClassDecl)
            inside += walk(childrenOf(d), indent, d, level);
          continue;
        }
        ++count;
        ++inside;
        int64_t below = d->kind == NodeKind::NamespaceDecl ? level : level + 1;
        if (!written)
        {
          inside += walk(childrenOf(d), indent, d, below);
          if (d->kind == NodeKind::EnumDecl)
            inside += walk(static_cast<EnumDecl*>(d)->members, indent, d, below);
          continue;
        }
        ++shownCount;
        // (what the parser named, as written: `test Name`, `suite Name`; a kind its text starts with once: `class Box`; none
        // where the text shows it: a function's parentheses, a variable's type, an enumerator in its enum, `using`)
        std::string shown = this->text(d, false), kind = this->server.kindWord(d);
        bool plain = d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::VariableDecl || d->kind == NodeKind::EnumeratorDecl ||
                     d->kind == NodeKind::UsingAliasDecl;
        if (own.find("__kpp_") != std::string::npos && own != "__kpp_program_main")
          shown = this->title(d);
        else if (!plain && shown.compare(0, kind.size() + 1, kind + " ") != 0)
          shown = kind + " " + shown;
        out += "\n" + indent + std::to_string(this->lineOf(file, placeToken(d))) + " " + shown;
        size_t mark = out.size();
        size_t within = walk(childrenOf(d), indent + "  ", d, below);
        if (d->kind == NodeKind::EnumDecl)
          within += walk(static_cast<EnumDecl*>(d)->members, indent + "  ", d, below);
        inside += within;
        if (within && depth >= 0 && below > depth)
          out.insert(mark, "  (" + std::to_string(within) + " in it)");
      }
      return inside;
    };
    walk(file->decls, "", nullptr, 0);
    return shownPath + ": " + std::to_string(count) + (count == 1 ? " declaration" : " declarations") +
           (shownCount < count ? ", " + std::to_string(shownCount) + " no deeper than " + std::to_string(depth) : std::string()) + out;
  }

  // ---- another revision's text (rev, diff) ----

  static fs::path gitProgram()
  {
    std::error_code ec;
    const char* path = getenv("PATH");
    std::string list = path ? path : "";
#ifdef _WIN32
    const char separator = ';';
#else
    const char separator = ':';
#endif
    for (size_t from = 0; from <= list.size();)
    {
      size_t end = list.find(separator, from);
      std::string dir = list.substr(from, end == std::string::npos ? std::string::npos : end - from);
      if (!dir.empty())
        for (const char* name : {"git.exe", "git"})
          if (fs::path candidate = fs::path(dir) / name; fs::is_regular_file(candidate, ec))
            return candidate;
      if (end == std::string::npos)
        break;
      from = end + 1;
    }
#ifdef _WIN32
    for (const char* candidate : {"C:\\Program Files\\Git\\cmd\\git.exe", "C:\\Program Files\\Git\\bin\\git.exe"})
      if (fs::is_regular_file(candidate, ec))
        return candidate;
#endif
    return {};
  }

  // What git writes for arguments, run in the project's folder, and its exit code (-1: it did not start, out says why).
  // Through a file: a process's output otherwise passes to this one's, which a protocol may own. input: what it reads.
  int git(const std::vector<std::string>& arguments, std::string& out, const std::string* input = nullptr)
  {
    out.clear();
    static const fs::path program = gitProgram();
    if (program.empty())
    {
      out = "git is not on the PATH";
      return -1;
    }
    static std::atomic<unsigned> serial{0};
    std::error_code ec;
    fs::path scratch = fs::temp_directory_path(ec) / ("kpp-query-git-" + std::to_string(host::processId()) + "-" + std::to_string(serial++) + ".txt");
    fs::remove(scratch, ec);
    // (no program the repository names runs)
    std::vector<std::string> all = {"-C", this->folder.string(), "-c", "core.fsmonitor=false", "-c", "core.quotepath=false"};
    all.insert(all.end(), arguments.begin(), arguments.end());
    host::Run how;
    how.appendTo = scratch;
    if (input)
    {
      how.inputFrom = fs::path(scratch).concat(".in");
      if (!writeText(how.inputFrom, *input))
      {
        out = "could not write " + how.inputFrom.generic_string();
        return -1;
      }
    }
    std::string why;
    int code = host::run(program.string(), all, how, why);
    readFile(scratch, out);
    fs::remove(scratch, ec);
    if (input)
      fs::remove(how.inputFrom, ec);
    if (code == -1)
      out = "git could not be started: " + why;
    return code;
  }

  bool revisionKnown(const std::string& rev, std::string& error)
  {
    if (rev.empty() || rev[0] == '-')
    {
      error = "`" + rev + "` is no revision";
      return false;
    }
    std::string out;
    int code = this->git({"rev-parse", "--verify", "--quiet", rev + "^{commit}"}, out);
    if (code == 0)
      return true;
    if (code == -1)
      error = out;
    else if (this->git({"rev-parse", "--git-dir"}, out) != 0)
      error = this->folder.generic_string() + " is in no git repository: there is no revision to read";
    else
      error = rev + " is no revision of the repository of " + this->project() + " (a commit, a branch or a tag is)";
    return false;
  }

  // A file's text at a revision, parsed alone: what it declares, nothing resolved. It lives as long as its answer.
  struct RevisionFile
  {
    Server& server;
    std::string path; // from the project's folder
    std::string text;
    SymbolTable symbols;
    std::vector<Token> tokens;
    ParsedFile parsed;
    KeptProgram program; // (its symbols alone: no global scope)
    size_t errors = 0;

    explicit RevisionFile(Server& server) : server(server) {}
    ~RevisionFile() { this->server.cache.starts.erase(&this->parsed); }
  };

  // Null when the revision has no such file.
  std::unique_ptr<RevisionFile> fileAt(const std::string& rev, const std::string& path)
  {
    std::string text;
    if (this->git({"show", rev + ":./" + path}, text) != 0)
      return nullptr;
    return this->parsedAlone(path, std::move(text));
  }

  // Files' texts at a revision, read by one git process whatever their number: each path's, none for a path that is
  // no file there.
  std::vector<std::optional<std::string>> textsAt(const std::string& rev, const std::vector<std::string>& paths)
  {
    std::vector<std::optional<std::string>> texts(paths.size());
    if (paths.empty())
      return texts;
    // (a revision's path is from the repository's folder)
    std::string prefix, names, out;
    if (this->git({"rev-parse", "--show-prefix"}, prefix) != 0)
      return texts;
    prefix.erase(prefix.find_last_not_of("\r\n") + 1);
    for (const std::string& p : paths)
      names += rev + ":" + prefix + p + "\n";
    if (this->git({"cat-file", "--batch"}, out, &names) != 0)
      return texts;
    // Each answer: `OBJECT TYPE SIZE`, a line break, SIZE bytes and a line break; or `NAME missing`.
    size_t at = 0;
    for (size_t i = 0; i < paths.size() && at < out.size(); ++i)
    {
      size_t end = out.find('\n', at);
      if (end == std::string::npos)
        break;
      std::string head = out.substr(at, end - at);
      at = end + 1;
      size_t space = head.rfind(' ');
      if (space == std::string::npos || space + 1 >= head.size() || head.find_first_not_of("0123456789", space + 1) != std::string::npos)
        continue; // (missing)
      size_t size = size_t(std::stoull(head.substr(space + 1)));
      if (at + size > out.size())
        break;
      if (head.find(" blob ") != std::string::npos)
        texts[i] = out.substr(at, size);
      at += size + 1;
    }
    return texts;
  }

  std::unique_ptr<RevisionFile> parsedAlone(const std::string& path, std::string text)
  {
    auto file = std::make_unique<RevisionFile>(this->server);
    file->path = path;
    file->text = std::move(text);
    LexResult lexed = lex(file->text, file->symbols);
    file->tokens = std::move(lexed.tokens);
    file->parsed.path = path;
    parseFile(file->tokens, file->text, file->symbols, file->parsed, Dialect::KppSource, nullptr);
    file->parsed.tokens = &file->tokens;
    file->parsed.text = file->text;
    file->errors = lexed.errorCount + file->parsed.diagnostics.size();
    file->program.files = {&file->parsed};
    file->program.symbols = &file->symbols;
    return file;
  }

  struct RevisionDecl
  {
    Decl* decl;
    std::string name; // qualified, as its file nests it
    RevisionFile* file;
  };

  // The declarations a file parsed alone writes (those an outline shows), each with its qualified name.
  void declarationsOf(Queries& at, RevisionFile* file, Span<Decl*> decls, const Decl* owner, std::vector<RevisionDecl>& out)
  {
    for (Decl* d : decls)
    {
      if (!at.server.symbolKind(d) || d->builtin || writtenByParser(d, owner))
        continue;
      std::string own = declarationName(d, *at.program.symbols);
      if (own.empty() || isImplicitSuper(d))
        continue;
      if (hidden(d, own))
      {
        if (d->kind == NodeKind::ClassDecl)
          this->declarationsOf(at, file, childrenOf(d), d, out);
        continue;
      }
      out.push_back({d, at.qualified(d), file});
      this->declarationsOf(at, file, childrenOf(d), d, out);
      if (d->kind == NodeKind::EnumDecl)
        this->declarationsOf(at, file, static_cast<EnumDecl*>(d)->members, d, out);
    }
  }

  static bool nameEndsWith(const std::string& qualified, const std::vector<std::string>& wanted)
  {
    std::vector<std::string> parts = nameParts(withoutWord(qualified));
    return wanted.size() <= parts.size() && std::equal(wanted.rbegin(), wanted.rend(), parts.rbegin());
  }

  // The files a `git grep -l` of a revision listed (REV:PATH a line), as paths from the project's folder.
  static std::vector<std::string> listedFiles(const std::string& listed, const std::string& rev)
  {
    std::vector<std::string> paths;
    for (size_t from = 0; from < listed.size();)
    {
      size_t end = listed.find('\n', from);
      std::string line = listed.substr(from, end == std::string::npos ? std::string::npos : end - from);
      while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
        line.pop_back();
      if (line.compare(0, rev.size() + 1, rev + ":") == 0)
        paths.push_back(line.substr(rev.size() + 1));
      if (end == std::string::npos)
        break;
      from = end + 1;
    }
    return paths;
  }

  // At most this many files of a revision are parsed for one answer.
  static constexpr size_t REVISION_FILES = 300;

  struct RevisionFound
  {
    std::vector<std::unique_ptr<RevisionFile>> files;
    std::vector<RevisionDecl> decls;
  };

  // The declarations of a name at a revision: in the files that declare it now, else (moved or removed since, another
  // branch's) in the files whose text has its last part there. None: false, and error says where it was looked for.
  bool declaredAt(const std::string& name, const std::string& rev, RevisionFound& out, std::string& error)
  {
    std::vector<std::string> wanted = nameParts(withoutWord(name));
    if (wanted.empty())
    {
      error = "no name given";
      return false;
    }
    if (!this->revisionKnown(rev, error))
      return false;
    std::vector<std::string> paths;
    std::string ignored;
    for (Decl* d : this->lookup(name, ignored))
      for (Decl* x : {d, this->global().definitionOf(d)})
        if (x && hasTokens(x))
          if (std::string p = this->pathOf(x->file); !fs::path(p).is_absolute() && std::find(paths.begin(), paths.end(), p) == paths.end())
            paths.push_back(p);
    size_t known = paths.size(), missing = 0;
    auto search = [&](size_t from)
    {
      std::vector<std::string> asked(paths.begin() + std::min(from, paths.size()), paths.begin() + std::min(from + REVISION_FILES, paths.size()));
      std::vector<std::optional<std::string>> texts = this->textsAt(rev, asked);
      for (size_t i = 0; i < asked.size(); ++i)
      {
        if (!texts[i])
        {
          ++missing;
          continue;
        }
        std::unique_ptr<RevisionFile> file = this->parsedAlone(asked[i], std::move(*texts[i]));
        Queries at{this->server, file->program, this->folder};
        std::vector<RevisionDecl> all;
        this->declarationsOf(at, file.get(), file->parsed.decls, nullptr, all);
        size_t before = out.decls.size();
        for (RevisionDecl& r : all)
          if (nameEndsWith(r.name, wanted))
            out.decls.push_back(std::move(r));
        if (out.decls.size() > before)
          out.files.push_back(std::move(file));
      }
    };
    search(0);
    size_t others = 0;
    std::string word = wanted.back().compare(0, 8, "operator") == 0 ? "operator" : wanted.back();
    if (out.decls.empty())
    {
      std::string listed;
      this->git({"grep", "-l", "-w", "-F", "-e", word, rev, "--", "*.kpp"}, listed);
      for (const std::string& p : listedFiles(listed, rev))
        if (std::find(paths.begin(), paths.end(), p) == paths.end())
          paths.push_back(p);
      others = paths.size() - known;
      search(known);
    }
    if (!out.decls.empty())
      return true;
    error = withoutWord(name) + " is not declared at " + rev + ": ";
    if (known)
      error += std::string(missing ? "the file that declares it now is not there" : "the file that declares it now does not declare it there") + " (" + paths[0] +
               (known > 1 ? ", ..." : "") + "), nor does ";
    else
      error += "the program has no such name now, and neither does ";
    error += others == 0 ? "any file there have the word " + word
             : "any of the " + std::to_string(std::min(others, REVISION_FILES)) + (others > REVISION_FILES ? " first" : "") + " files there that have the word " + word;
    return false;
  }

  // Of a member function's declaration in its class and its definition outside, the definition alone.
  static void definitionsFirst(std::vector<RevisionDecl>& decls)
  {
    auto defined = [](const RevisionDecl& r) { return r.decl->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(r.decl)->body; };
    if (std::any_of(decls.begin(), decls.end(), defined))
      std::erase_if(decls, [&](const RevisionDecl& r) { return r.decl->kind == NodeKind::FunctionDecl && !defined(r); });
  }

  static std::string lineRange(size_t first, size_t last) { return std::to_string(first) + (last != first ? "-" + std::to_string(last) : std::string()); }

  // body's answer from a revision's file.
  std::string bodyAt(const std::string& name, const std::string& rev, size_t limit, bool full, std::string& error)
  {
    RevisionFound found;
    if (!this->declaredAt(name, rev, found, error))
      return std::string();
    definitionsFirst(found.decls);
    std::string out;
    size_t shown = std::min<size_t>(found.decls.size(), 4);
    for (size_t k = 0; k < shown; ++k)
    {
      const RevisionDecl& r = found.decls[k];
      Queries at{this->server, r.file->program, this->folder};
      at.cut = this->cut;
      size_t firstLine = 0, lastLine = 0;
      at.linesOf(r.decl, firstLine, lastLine);
      out += (k ? "\n" : "") + at.title(r.decl) + "  " + r.file->path + ":" + lineRange(firstLine, lastLine) + " at " + rev;
      out += at.numberedLines(r.decl, at.commentStart(&r.file->parsed, firstLine), firstLine, lastLine, limit, full);
    }
    if (found.decls.size() > shown)
      out += "\n... " + std::to_string(found.decls.size() - shown) + " more declarations so named at " + rev;
    return out;
  }

  // Lines then and now as a unified diff's hunks, three lines around each change, numbered from thenFirst and nowFirst.
  // False when they differ in more lines than a table of them holds.
  static bool diffOf(const std::vector<std::string>& a, const std::vector<std::string>& b, size_t thenFirst, size_t nowFirst, std::string& out, size_t& added,
                     size_t& removed)
  {
    size_t head = 0, tail = 0;
    while (head < a.size() && head < b.size() && a[head] == b[head])
      ++head;
    while (tail < a.size() - head && tail < b.size() - head && a[a.size() - 1 - tail] == b[b.size() - 1 - tail])
      ++tail;
    size_t n = a.size() - head - tail, m = b.size() - head - tail;
    if (n * m > 4000000)
      return false;
    std::vector<uint32_t> common((n + 1) * (m + 1), 0);
    auto at = [&](size_t i, size_t j) -> uint32_t& { return common[i * (m + 1) + j]; };
    for (size_t i = n; i-- > 0;)
      for (size_t j = m; j-- > 0;)
        at(i, j) = a[head + i] == b[head + j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
    struct Op
    {
      char kind;
      size_t then, now; // the next line of each
    };
    std::vector<Op> ops;
    for (size_t k = 0; k < head; ++k)
      ops.push_back({' ', k, k});
    for (size_t i = 0, j = 0; i < n || j < m;)
      if (i < n && j < m && a[head + i] == b[head + j])
        ops.push_back({' ', head + i++, head + j++});
      else if (i < n && (j == m || at(i + 1, j) >= at(i, j + 1)))
        ops.push_back({'-', head + i++, head + j});
      else
        ops.push_back({'+', head + i, head + j++});
    for (size_t k = 0; k < tail; ++k)
      ops.push_back({' ', head + n + k, head + m + k});
    added = removed = 0;
    for (size_t k = 0; k < ops.size();)
    {
      if (ops[k].kind == ' ')
      {
        ++k;
        continue;
      }
      // (a hunk: to the last change with no more than six unchanged lines before the next)
      size_t from = k >= 3 ? k - 3 : 0, last = k;
      for (size_t x = k, same = 0; x < ops.size() && same <= 6; ++x)
        if (ops[x].kind == ' ')
          ++same;
        else
          last = x, same = 0;
      size_t to = std::min(ops.size(), last + 4), thenCount = 0, nowCount = 0;
      std::string lines;
      for (size_t x = from; x < to; ++x)
      {
        thenCount += ops[x].kind != '+';
        nowCount += ops[x].kind != '-';
        added += ops[x].kind == '+';
        removed += ops[x].kind == '-';
        lines += "\n" + std::string(1, ops[x].kind) + (ops[x].kind == '+' ? b[ops[x].now] : a[ops[x].then]);
      }
      out += "\n@@ -" + std::to_string(thenFirst + ops[from].then) + "," + std::to_string(thenCount) + " +" + std::to_string(nowFirst + ops[from].now) + "," +
             std::to_string(nowCount) + " @@" + lines;
      k = to;
    }
    return true;
  }

  // A declaration's text now against its text at a revision.
  std::string bodyDiff(const std::string& name, int64_t line, const std::string& rev, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty() || !this->revisionKnown(rev, error))
      return std::string();
    std::vector<Decl*> now;
    for (Decl* d : found)
    {
      Decl* defined = this->global().definitionOf(d);
      Decl* shown = defined && hasTokens(defined) ? defined : d;
      if (hasTokens(shown) && shown->kind != NodeKind::NamespaceDecl && std::find(now.begin(), now.end(), shown) == now.end())
        now.push_back(shown);
    }
    if (now.size() != 1)
    {
      error = now.empty() ? name + " has no text of its own to compare" : std::to_string(now.size()) + " declarations are named " + name + ": line picks the one to compare";
      for (Decl* d : now)
        error += "\n  " + this->title(d) + "  " + this->place(d);
      return std::string();
    }
    Decl* d = now[0];
    size_t firstLine = 0, lastLine = 0;
    this->linesOf(d, firstLine, lastLine);
    size_t from = this->commentStart(d->file, firstLine);
    std::string head = this->title(d) + "  " + this->pathOf(d->file) + ":" + lineRange(firstLine, lastLine) + " against " + rev;
    RevisionFound then;
    std::string why;
    if (!this->declaredAt(this->qualified(d), rev, then, why))
      return head + ": new since (" + why + ")";
    definitionsFirst(then.decls);
    // (of overloads there: the one declared as this one is)
    if (then.decls.size() > 1)
    {
      std::string written = this->text(d, false);
      std::vector<RevisionDecl> same;
      for (const RevisionDecl& r : then.decls)
        if (Queries{this->server, r.file->program, this->folder}.text(r.decl, false) == written)
          same.push_back(r);
      if (same.size() != 1)
      {
        error = std::to_string(then.decls.size()) + " declarations are named " + this->qualified(d) + " at " + rev + ", " +
                (same.empty() ? "none" : "several") + " declared as this one is: body with rev shows them";
        return std::string();
      }
      then.decls = same;
    }
    const RevisionDecl& r = then.decls[0];
    Queries at{this->server, r.file->program, this->folder};
    size_t thenFirst = 0, thenLast = 0;
    at.linesOf(r.decl, thenFirst, thenLast);
    size_t thenFrom = at.commentStart(&r.file->parsed, thenFirst);
    std::vector<std::string> a, b;
    for (size_t l = thenFrom; l <= thenLast; ++l)
      a.push_back(at.rawLine(&r.file->parsed, l));
    for (size_t l = from; l <= lastLine; ++l)
      b.push_back(this->rawLine(d->file, l));
    head += " (" + r.file->path + ":" + lineRange(thenFirst, thenLast) + " there): ";
    std::string hunks;
    size_t added = 0, removed = 0;
    if (!diffOf(a, b, thenFrom, from, hunks, added, removed))
    {
      error = head + "too many lines differ for a diff (" + std::to_string(a.size()) + " lines there, " + std::to_string(b.size()) + " now): body with rev shows that text";
      return std::string();
    }
    if (hunks.empty())
      return head + "no difference" + this->errorsNote();
    return head + std::to_string(added) + (added == 1 ? " line added, " : " lines added, ") + std::to_string(removed) + " removed" + hunks + this->errorsNote();
  }

  // outline's answer of a file at a revision.
  std::string outlineAt(const std::string& path, const std::string& rev, int64_t depth, std::string& error)
  {
    if (!this->revisionKnown(rev, error))
      return std::string();
    std::error_code ec;
    fs::path wanted = fs::path(path).is_absolute() ? fs::path(path) : this->folder / path;
    fs::path normal = fs::absolute(wanted, ec).lexically_normal(), relative = normal.lexically_relative(this->folder);
    if (relative.empty() || relative.begin()->string() == "..")
    {
      error = normal.generic_string() + " is outside this project (" + this->project() + "): a revision's files are read from its folder";
      return std::string();
    }
    std::unique_ptr<RevisionFile> file = this->fileAt(rev, relative.generic_string());
    if (!file)
    {
      error = relative.generic_string() + " is not at " + rev;
      return std::string();
    }
    Queries at{this->server, file->program, this->folder};
    return at.outlineOf(&file->parsed, file->path + " at " + rev + (file->errors ? " (it does not parse whole there)" : ""), depth);
  }

  // members' answer of a class, struct or enum as its file declares it at a revision.
  std::string membersAt(const std::string& name, const std::string& rev, const std::string& asked, const std::string& filter, std::string& error)
  {
    RevisionFound found;
    if (!this->declaredAt(name, rev, found, error))
      return std::string();
    std::string out, wantedFilter = lower(filter);
    for (const RevisionDecl& r : found.decls)
    {
      if (r.decl->kind != NodeKind::ClassDecl && r.decl->kind != NodeKind::EnumDecl)
        continue;
      Queries at{this->server, r.file->program, this->folder};
      std::vector<std::string> rows;
      auto list = [&](Span<Decl*> members)
      {
        for (Decl* m : members)
        {
          if (!at.server.symbolKind(m) || m->builtin || writtenByParser(m, r.decl) || isImplicitSuper(m))
            continue;
          std::string own = declarationName(m, *at.program.symbols);
          if (own.empty() || hidden(m, own) || (!wantedFilter.empty() && lower(own).find(wantedFilter) == std::string::npos))
            continue;
          bool field = m->kind == NodeKind::VariableDecl || m->kind == NodeKind::EnumeratorDecl, method = m->kind == NodeKind::FunctionDecl;
          if ((asked == "fields" && !field) || (asked == "methods" && !method) || (asked == "types" && (field || method)))
            continue;
          std::string row = "  " + std::to_string(at.lineOf(m->file, placeToken(m))) + " ";
          if (r.decl->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(r.decl)->keyword == Kw::class_)
            row += std::string(accessWord(m, r.decl)) + " ";
          row += at.text(m, false);
          if (std::string c = at.server.docComment(at.program, m); !c.empty())
            row += "  // " + firstLine(c);
          rows.push_back(row);
        }
      };
      list(childrenOf(r.decl));
      if (r.decl->kind == NodeKind::EnumDecl)
        list(static_cast<EnumDecl*>(r.decl)->members);
      out += (out.empty() ? "" : "\n") + at.title(r.decl) + "  " + r.file->path + ":" + std::to_string(at.lineOf(r.decl->file, placeToken(r.decl))) + " at " + rev +
             ", as its file declares it there (no inherited members, no instantiations): " + std::to_string(rows.size()) +
             (rows.size() == 1 ? " member" : " members") + (filter.empty() ? "" : " with " + filter + " in the name");
      for (const std::string& row : rows)
        out += "\n" + row;
    }
    if (out.empty())
    {
      const RevisionDecl& r = found.decls[0];
      error = Queries{this->server, r.file->program, this->folder}.title(r.decl) + " (" + r.file->path + " at " + rev + ") is no class, struct or enum: it has no members";
    }
    return out;
  }

  // find's answer from a revision's files: the declarations they write whose names hold the text.
  std::string findAt(const std::string& query, const std::string& rev, size_t limit, std::string& error)
  {
    if (!this->revisionKnown(rev, error))
      return std::string();
    std::string written = withoutWord(query);
    size_t colons = written.rfind("::");
    std::string scope = colons == std::string::npos ? std::string() : written.substr(0, colons);
    std::string last = lower(colons == std::string::npos ? written : written.substr(colons + 2));
    std::string word = !last.empty() ? last : scope.substr(scope.rfind("::") == std::string::npos ? 0 : scope.rfind("::") + 2);
    if (word.empty())
    {
      error = "no text given";
      return std::string();
    }
    std::string listed;
    this->git({"grep", "-l", "-i", "-F", "-e", word, rev, "--", "*.kpp"}, listed);
    std::vector<std::string> paths = listedFiles(listed, rev);
    struct Row
    {
      int rank;
      std::string name, line;
    };
    std::vector<Row> rows;
    std::vector<std::string> asked(paths.begin(), paths.begin() + std::min(paths.size(), REVISION_FILES));
    std::vector<std::optional<std::string>> texts = this->textsAt(rev, asked);
    for (size_t i = 0; i < asked.size(); ++i)
    {
      if (!texts[i])
        continue;
      std::unique_ptr<RevisionFile> file = this->parsedAlone(asked[i], std::move(*texts[i]));
      Queries at{this->server, file->program, this->folder};
      std::vector<RevisionDecl> all;
      this->declarationsOf(at, file.get(), file->parsed.decls, nullptr, all);
      for (const RevisionDecl& r : all)
      {
        std::string full = withoutWord(r.name);
        size_t at2 = full.rfind("::");
        std::string own = lower(at2 == std::string::npos ? full : full.substr(at2 + 2)), container = at2 == std::string::npos ? std::string() : full.substr(0, at2);
        if (own.find(last) == std::string::npos || !scopeMatches(container, scope))
          continue;
        rows.push_back({own == last ? 0 : own.compare(0, last.size(), last) == 0 ? 1 : 2, r.name,
                        at.title(r.decl) + "  " + file->path + ":" + std::to_string(at.lineOf(r.decl->file, placeToken(r.decl)))});
      }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return std::tie(a.rank, a.name, a.line) < std::tie(b.rank, b.name, b.line); });
    std::string out = std::to_string(rows.size()) + (rows.size() == 1 ? " declaration" : " declarations") + " at " + rev + " named like " + written +
                      ", as the files there declare them (nothing resolved: no instantiations, no members the compiler adds)";
    if (paths.size() > REVISION_FILES)
      out += "; of the " + std::to_string(paths.size()) + " files that have the text, the first " + std::to_string(REVISION_FILES) + " were read";
    for (size_t k = 0; k < rows.size() && k < limit; ++k)
      out += "\n" + rows[k].line;
    if (rows.size() > limit)
      out += "\n... " + std::to_string(rows.size() - limit) + " more (limit shows more)";
    return out;
  }

  // ---- what holds a type (references, as field) ----

  // How a type holds a class or enum: itself, through a pointer, a reference or an owning pointer (T^, std::UniquePtr<T>),
  // also as a template's argument (a container's elements).
  struct Held
  {
    bool value = false, pointer = false, reference = false, owning = false;

    bool any() const { return this->value || this->pointer || this->reference || this->owning; }

    std::string words() const
    {
      std::string out;
      auto add = [&](bool is, const char* word)
      {
        if (is)
          out += (out.empty() ? "" : ", ") + std::string(word);
      };
      add(this->pointer, "pointer");
      add(this->reference, "reference");
      add(this->owning, "owning pointer");
      add(this->value, "by value");
      return out;
    }
  };

  // how: 0 itself, 1 behind a pointer, 2 a reference, 3 an owning pointer.
  void holds(const Ty* t, Decl* target, int how, int depth, Held& out)
  {
    if (!t || depth > 24)
      return;
    switch (t->kind)
    {
    case TyKind::Pointer:
      this->holds(t->inner, target, how == 0 ? 1 : how, depth + 1, out);
      break;
    case TyKind::LRef:
    case TyKind::RRef:
      this->holds(t->inner, target, how == 0 ? 2 : how, depth + 1, out);
      break;
    case TyKind::Array:
    case TyKind::Vector:
      this->holds(t->inner, target, how, depth + 1, out);
      break;
    case TyKind::Pack:
      for (const Ty* a : t->args)
        this->holds(a, target, how, depth + 1, out);
      break;
    case TyKind::Class:
    case TyKind::Enum:
    {
      if (!t->decl)
        break;
      if (this->server.canonical(this->global(), t->decl) == target)
        (how == 0 ? out.value : how == 1 ? out.pointer : how == 2 ? out.reference : out.owning) = true;
      bool owns = how == 0 && t->kind == TyKind::Class && declarationName(t->decl, *this->program.symbols) == "UniquePtr";
      for (const Ty* a : t->args)
        this->holds(a, target, owns ? 3 : how, depth + 1, out);
      break;
    }
    default:
      break; // (a function's parameters and result are not held)
    }
  }

  // references' answer with as field: the data members whose types hold the class or enum named, and the lambda
  // captures written out that do. One pass over the program's classes and lambdas; nothing is kept.
  std::string holders(const std::string& name, int64_t line, size_t limit, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    GlobalScope& global = this->global();
    Decl* target = nullptr;
    for (Decl* d : found)
    {
      if (d->kind == NodeKind::UsingAliasDecl)
        if (const Ty* t = global.typeOfDecl(d); t && (t->kind == TyKind::Class || t->kind == TyKind::Enum) && t->decl)
          d = t->decl;
      if (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl)
        continue;
      Decl* c = this->server.canonical(global, d);
      if (target && c != target)
      {
        error = "several types are named " + name + ": a qualified name or line picks one";
        return std::string();
      }
      target = c;
    }
    if (!target)
    {
      error = "references: as field is for a class, a struct or an enum, not " + this->title(found[0]) + "  " + this->place(found[0]);
      return std::string();
    }
    struct Row
    {
      size_t line;
      std::string text;
    };
    std::map<std::string, std::vector<Row>> fields, captures; // by file
    size_t fieldCount = 0, captureCount = 0;
    std::function<void(Span<Decl*>, const Decl*)> walk = [&](Span<Decl*> decls, const Decl* owner)
    {
      for (Decl* d : decls)
      {
        if (d->kind == NodeKind::NamespaceDecl || d->kind == NodeKind::ClassDecl)
          walk(childrenOf(d), d);
        else if (d->kind == NodeKind::VariableDecl && owner && owner->kind == NodeKind::ClassDecl && hasTokens(d) && !writtenByParser(d, owner))
        {
          Held held;
          this->holds(global.typeOfDecl(d), target, 0, 0, held);
          if (!held.any())
            continue;
          ++fieldCount;
          fields[this->pathOf(d->file)].push_back({this->lineOf(d->file, placeToken(d)), this->qualified(d) + ": " + this->text(d, false) + "  (" + held.words() + ")"});
        }
      }
    };
    for (const ParsedFile* f : this->program.files)
    {
      if (!f->tokens || f->path.empty() || f->path[0] == '<' || f->isImported || isGeneratedSource(f->path))
        continue;
      walk(f->decls, nullptr);
      forEachNode(f->decls, [&](Node* n)
      {
        if (n->kind != NodeKind::LambdaExpr)
          return;
        LambdaExpr* lambda = static_cast<LambdaExpr*>(n);
        FunctionDecl* function = nullptr;
        std::string names;
        Held all;
        for (const LambdaCapture& c : lambda->captures)
        {
          Held held;
          std::string captured;
          if (c.isThis)
          {
            if (!function)
              function = enclosingFunction(f->decls, n->token);
            Decl* cls = enclosingType(&global, f->decls, n->token, function);
            if (cls && this->server.canonical(global, cls) == target)
              held.reference = true; // (`this` is a reference)
            captured = "this";
          }
          else
          {
            Decl* variable = c.decl;
            if (!variable && c.symbol != UINT32_MAX)
            {
              if (!function)
                function = enclosingFunction(f->decls, n->token);
              variable = this->server.lookupBefore(this->program, f, c.symbol, n->token, function);
            }
            if (!variable || (variable->kind != NodeKind::VariableDecl && variable->kind != NodeKind::ParamDecl))
              continue;
            this->holds(global.typeOfDecl(variable), target, c.byRef ? 2 : 0, 0, held);
            captured = c.symbol != UINT32_MAX ? std::string(this->program.symbols->name(c.symbol)) : declarationName(variable, *this->program.symbols);
          }
          if (!held.any())
            continue;
          names += (names.empty() ? "" : ", ") + captured;
          all.value |= held.value, all.pointer |= held.pointer, all.reference |= held.reference, all.owning |= held.owning;
        }
        if (names.empty())
          return;
        ++captureCount;
        size_t at = this->lineOf(f, n->token);
        captures[this->pathOf(f)].push_back({at, this->enclosing(f, n->token) + " captures " + names + "  (" + all.words() + "): " + this->lineText(f, at, 120)});
      });
    }
    auto listed = [&](std::map<std::string, std::vector<Row>>& byFile)
    {
      std::string out;
      size_t shown = 0, left = 0;
      for (auto& [path, rows] : byFile)
      {
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return std::tie(a.line, a.text) < std::tie(b.line, b.text); });
        if (shown >= limit)
        {
          left += rows.size();
          continue;
        }
        out += "\n" + path;
        for (const Row& row : rows)
          if (shown++ < limit)
            out += "\n  " + std::to_string(row.line) + " " + row.text;
          else
            ++left;
      }
      if (left)
        out += "\n... " + std::to_string(left) + " more (limit shows more)";
      return out;
    };
    std::string out = std::to_string(fieldCount) + (fieldCount == 1 ? " data member holds " : " data members hold ") + this->qualified(target) +
                      " (itself, a pointer, a reference or an owning pointer to it, or a container of those)" +
                      (fieldCount ? " in " + std::to_string(fields.size()) + (fields.size() == 1 ? " file" : " files") : std::string()) + listed(fields);
    out += "\n" + std::to_string(captureCount) + (captureCount == 1 ? " lambda captures it" : " lambdas capture it") +
           " by a capture written out (what a default capture, [&] or [=], takes is not listed)" + listed(captures);
    return out + this->errorsNote();
  }

  // ---- what a function can write (effects) ----

  // Whether a type is one a call goes through without naming a function: a function pointer, a member function pointer
  // or a std::Function.
  bool isFunctionValue(const Ty* t)
  {
    for (int depth = 0; t && depth < 8 && (t->kind == TyKind::LRef || t->kind == TyKind::RRef || t->kind == TyKind::Pointer); ++depth)
    {
      if (t->kind == TyKind::Pointer && t->inner && t->inner->kind == TyKind::Function)
        return true;
      t = t->inner;
    }
    if (!t)
      return false;
    return t->kind == TyKind::Function || t->kind == TyKind::MemberPointer ||
           (t->kind == TyKind::Class && t->decl && declarationName(t->decl, *this->program.symbols).compare(0, 8, "Function") == 0 &&
            this->qualified(t->decl).compare(0, 13, "std::Function") == 0);
  }

  // What a function's code calls, for the walks from a function down (effects, callees, path): the functions its text
  // names, a virtual one's overrides, the operators and constructors its text calls without a name, and the destructors
  // it runs: its locals', its by-value parameters', its temporaries', a delete's, and a destructor's own members' and
  // bases'. Made for one answer and freed with it.
  struct Calls
  {
    Queries& q;
    GlobalScope& global;
    // (the operators and constructions of each file, by token)
    std::unordered_map<const ParsedFile*, std::vector<std::pair<uint32_t, const Decl*>>> operators;
    std::unordered_map<const ParsedFile*, std::vector<std::pair<uint32_t, const Server::Cache::Construction*>>> constructions;
    std::unordered_map<Decl*, Decl*> canonicals;

    explicit Calls(Queries& q) : q(q), global(q.global())
    {
      q.server.knowReferences(q.program);
      q.server.knowConstructions(q.program);
      for (const Server::Cache::OperatorUse& u : q.server.cache.operatorUses)
        this->operators[u.file].push_back({u.token, u.callee});
      for (const Server::Cache::Construction& c : q.server.cache.constructions)
        this->constructions[c.file].push_back({c.token, &c});
      for (auto& [f, list] : this->operators)
        std::sort(list.begin(), list.end());
      for (auto& [f, list] : this->constructions)
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    }

    Decl* canonical(Decl* d)
    {
      auto [it, fresh] = this->canonicals.emplace(d, nullptr);
      if (fresh)
        it->second = this->q.server.canonical(this->global, d);
      return it->second;
    }

    // A function's definition with its body, null when it has none here.
    FunctionDecl* bodyOf(Decl* function)
    {
      Decl* defined = this->global.definitionOf(function);
      if (!defined || !hasTokens(defined))
        defined = function;
      if (defined->kind != NodeKind::FunctionDecl || !static_cast<FunctionDecl*>(defined)->body || !hasTokens(defined))
        return nullptr;
      return static_cast<FunctionDecl*>(defined);
    }

    ClassDecl* classOf(const Ty* t)
    {
      while (t && t->kind == TyKind::Array)
        t = t->inner;
      if (!t || t->kind != TyKind::Class || t->isBraceList() || !t->decl)
        return nullptr;
      Decl* defined = this->global.definitionOf(t->decl);
      Decl* cls = defined ? defined : t->decl;
      return cls->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(cls) : nullptr;
    }

    // The destructors that destroying an object of a class runs first: the one it writes, else (it writes none) those
    // of its data members and bases. A std::UniquePtr's (a `T^`'s) also what deleting its object runs.
    template<class F>
    void destructorsOf(const Ty* t, std::unordered_set<const Decl*>& seen, int depth, F&& found)
    {
      ClassDecl* c = this->classOf(t);
      if (!c || depth > 16 || !seen.insert(c).second)
        return;
      while (t->kind == TyKind::Array)
        t = t->inner;
      if (!t->args.empty() && t->args[0] && this->q.qualified(c).compare(0, 14, "std::UniquePtr") == 0)
        this->deleted(t->args[0], seen, depth + 1, found);
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor))
        {
          found(m);
          return;
        }
      this->membersDestroyed(c, seen, depth, found);
    }

    template<class F>
    void membersDestroyed(ClassDecl* c, std::unordered_set<const Decl*>& seen, int depth, F&& found)
    {
      if (!c->templateParams.empty())
        return; // (a template's members have their types in its instances)
      for (Decl* m : c->members)
        if (m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static))
          this->destructorsOf(this->global.typeOfDecl(m), seen, depth + 1, found);
      for (const ClassDecl::Base& b : c->bases)
        if (b.type)
          this->destructorsOf(this->global.typeOfAst(b.type, c), seen, depth + 1, found);
    }

    // `delete p` of a pointer to t: its class's destructors, and those of the classes derived from it, any of which the
    // object may be.
    template<class F>
    void deleted(const Ty* t, std::unordered_set<const Decl*>& seen, int depth, F&& found)
    {
      ClassDecl* c = this->classOf(t);
      if (!c)
        return;
      this->destructorsOf(t, seen, depth, found);
      for (ClassDecl* x : this->q.server.derivedOf(this->q.program, this->canonical(c)))
        if (seen.insert(x).second)
        {
          bool written = false;
          for (Decl* m : x->members)
            if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Destructor))
              found(m), written = true;
          if (!written)
            this->membersDestroyed(x, seen, depth, found);
        }
    }

    // Each call in a function's code (defined: bodyOf's): call(callee, file, token, virtualFunction), the last the
    // virtual function called when callee is an override that call may run instead; use(occurrence, variable) for each
    // variable, data member or parameter its text names; unfollowed(file, token) for a call through a function's value.
    template<class Call, class Use, class Unfollowed>
    void each(FunctionDecl* defined, Call&& call, Use&& use, Unfollowed&& unfollowed)
    {
      const ParsedFile* f = defined->file;
      const std::vector<Token>& tokens = *f->tokens;
      uint32_t from = defined->token, to = std::min<uint32_t>(defined->endToken, uint32_t(tokens.size()));
      const std::vector<Occurrence>& list = this->q.server.occurrencesOf(f);
      for (auto o = std::lower_bound(list.begin(), list.end(), from, [](const Occurrence& x, uint32_t t) { return x.token < t; }); o != list.end() && o->token < to; ++o)
      {
        if (o->declaration || !o->decl)
          continue;
        Decl* used = this->canonical(o->decl);
        if (used->kind == NodeKind::FunctionDecl)
        {
          call(used, f, o->token, static_cast<Decl*>(nullptr));
          // (a virtual call runs any override)
          if (used->flags & (DF_Virtual | DF_Override | DF_Pure))
            if (Decl* owner = this->global.owningClass(used))
              for (ClassDecl* x : this->q.server.derivedOf(this->q.program, this->canonical(owner)))
                for (Decl* m : x->members)
                  if (m->kind == NodeKind::FunctionDecl &&
                      this->q.server.sameVirtualFunction(this->global, static_cast<FunctionDecl*>(used), static_cast<FunctionDecl*>(m)))
                    call(m, f, o->token, used);
          continue;
        }
        if (used->kind != NodeKind::VariableDecl && used->kind != NodeKind::ParamDecl)
          continue;
        // (a call through a function's value: `visit(x)`, `(*visit)(x)`)
        uint32_t next = o->token + 1;
        if (next < to && tokens[next].is(P::RParen))
          ++next;
        if (next < to && tokens[next].is(P::LParen) && this->q.isFunctionValue(this->global.typeOfDecl(used)))
          unfollowed(f, o->token);
        use(*o, used);
      }
      if (auto found = this->operators.find(f); found != this->operators.end())
        for (auto u = std::lower_bound(found->second.begin(), found->second.end(), std::pair<uint32_t, const Decl*>{from, nullptr}); u != found->second.end() && u->first < to; ++u)
          call(const_cast<Decl*>(u->second), f, u->first, static_cast<Decl*>(nullptr));
      if (auto found = this->constructions.find(f); found != this->constructions.end())
        for (auto c = std::lower_bound(found->second.begin(), found->second.end(), from, [](const auto& x, uint32_t t) { return x.first < t; });
             c != found->second.end() && c->first < to; ++c)
          if (c->second->cls && c->second->cls->decl)
            if (Decl* chosen = this->global.chooseConstructor(c->second->cls, c->second->args, nullptr, nullptr, c->second->copyInit))
              call(chosen, f, c->first, static_cast<Decl*>(nullptr));
      // The destructors it runs.
      if (!defined->templateParams.empty())
        return; // (a template's own code has no types: its instances do)
      std::unordered_set<const Decl*> seen;
      uint32_t at = defined->token;
      auto destroyed = [&](Decl* destructor) { call(destructor, f, at, static_cast<Decl*>(nullptr)); };
      if (defined->flags & DF_Destructor)
        if (Decl* owner = this->global.owningClass(defined))
          if (Decl* cls = this->global.definitionOf(owner); cls && cls->kind == NodeKind::ClassDecl)
            this->membersDestroyed(static_cast<ClassDecl*>(cls), seen, 0, destroyed);
      for (Decl* p : defined->params)
        if (p && p->kind == NodeKind::ParamDecl)
          at = p->token, this->destructorsOf(this->global.typeOfDecl(p), seen, 0, destroyed);
      // (a returned value is the caller's to destroy)
      std::unordered_set<const Node*> returned;
      auto resultOf = [&](Expr* e, Decl* callee) -> const Ty*
      {
        if (returned.count(e))
          return nullptr;
        if (callee && callee->kind == NodeKind::FunctionDecl && callee->templateParams.empty())
          if (const Ty* ft = this->global.typeOfDecl(callee); ft && ft->kind == TyKind::Function)
            return ft->inner;
        return e->ty;
      };
      forEachNode(defined->body, [&](Node* n)
      {
        at = n->token;
        switch (n->kind)
        {
        case NodeKind::ReturnStmt:
          if (Expr* value = static_cast<ReturnStmt*>(n)->value)
            returned.insert(value);
          return;
        case NodeKind::VariableDecl:
          if (!(static_cast<Decl*>(n)->flags & DF_Static) && static_cast<Decl*>(n)->templateParams.empty())
            this->destructorsOf(this->global.typeOfDecl(static_cast<Decl*>(n)), seen, 0, destroyed);
          return;
        case NodeKind::DeleteExpr:
          if (Expr* operand = static_cast<DeleteExpr*>(n)->operand; operand && operand->ty)
            if (const Ty* pointer = this->global.types().stripRef(operand->ty); pointer && pointer->kind == TyKind::Pointer)
              this->deleted(pointer->inner, seen, 0, destroyed);
          return;
        case NodeKind::CallExpr:
        {
          auto* c = static_cast<CallExpr*>(n);
          this->destructorsOf(resultOf(c, c->callOperator ? c->callOperator : c->callee ? resolvedOf(c->callee) : nullptr), seen, 0, destroyed);
          return;
        }
        case NodeKind::FunctionalCastExpr:
          if (!returned.count(n))
            this->destructorsOf(static_cast<Expr*>(n)->ty, seen, 0, destroyed);
          return;
        case NodeKind::BinaryExpr:
          if (auto* b = static_cast<BinaryExpr*>(n); b->call == OperatorCall::Function && b->callee)
            this->destructorsOf(resultOf(b, b->callee), seen, 0, destroyed);
          return;
        case NodeKind::UnaryExpr:
          if (auto* u = static_cast<UnaryExpr*>(n); u->call == OperatorCall::Function && u->callee)
            this->destructorsOf(resultOf(u, u->callee), seen, 0, destroyed);
          return;
        case NodeKind::IndexExpr:
          if (auto* i = static_cast<IndexExpr*>(n); i->callee)
            this->destructorsOf(resultOf(i, i->callee), seen, 0, destroyed);
          return;
        default:
          return;
        }
      });
    }
  };

  // The data members and globals a function and everything it can call write (reads: read too), by class. A walk over
  // the calls in each function's code, from the one named; what it visited is freed with the answer.
  std::string effects(const std::string& name, int64_t line, size_t limit, bool reads, int64_t maxDepth, std::string& error, bool functions = false)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    for (Decl* d : found)
      if (d->kind != NodeKind::FunctionDecl)
      {
        error = "effects: of a function, not " + this->title(d) + "  " + this->place(d);
        return std::string();
      }
    Calls calls(*this);
    auto canonical = [&](Decl* d) { return calls.canonical(d); };
    struct Effect
    {
      bool written = false;
      Decl* in = nullptr; // the first function found to write it (else to read it)
      const ParsedFile* file = nullptr;
      uint32_t token = 0;
      size_t writers = 0, readers = 0;
      Decl* lastWriter = nullptr; // (a function's uses come together: one count per function)
      Decl* lastReader = nullptr;
    };
    std::unordered_map<Decl*, Effect> effects;
    std::vector<std::tuple<Decl*, const ParsedFile*, uint32_t>> unfollowed;
    std::vector<Decl*> bodiless;
    std::unordered_map<Decl*, int64_t> visited; // each function with its depth
    std::deque<Decl*> pending;
    size_t beyond = 0;
    auto reach = [&](Decl* callee, int64_t depth)
    {
      if (!callee || callee->kind != NodeKind::FunctionDecl)
        return;
      callee = canonical(callee);
      if (visited.count(callee))
        return;
      if (maxDepth >= 0 && depth > maxDepth)
      {
        ++beyond;
        return;
      }
      visited.emplace(callee, depth);
      pending.push_back(callee);
    };
    for (Decl* d : found)
      reach(d, 0);
    while (!pending.empty())
    {
      Decl* function = pending.front();
      pending.pop_front();
      int64_t depth = visited[function];
      FunctionDecl* defined = calls.bodyOf(function);
      if (!defined)
      {
        // (a pure virtual function's overrides are reached where it is called)
        if (!(function->flags & DF_Pure))
          bodiless.push_back(function);
        continue;
      }
      calls.each(defined, [&](Decl* callee, const ParsedFile*, uint32_t, Decl*) { reach(callee, depth + 1); }, [&](const Occurrence& o, Decl* used)
      {
        bool member = used->parent && used->parent->kind == NodeKind::ClassDecl;
        bool atFileScope = !used->parent || used->parent->kind == NodeKind::NamespaceDecl;
        if (used->kind != NodeKind::VariableDecl || !(member || atFileScope) || (atFileScope && enclosingFunction(used->file->decls, used->token)))
          return; // (a local, a parameter)
        if (!o.write && !reads)
          return;
        Effect& e = effects[used];
        if (!e.in || (o.write && !e.written))
          e.written = e.written || o.write, e.in = function, e.file = defined->file, e.token = o.token;
        if (o.write && e.lastWriter != function)
          ++e.writers, e.lastWriter = function;
        else if (!o.write && e.lastReader != function)
          ++e.readers, e.lastReader = function;
      }, [&](const ParsedFile* f, uint32_t token) { unfollowed.push_back({function, f, token}); });
    }
    // By class (globals first), each name once: `name  written in FUNCTION  place`; without functions, `name (N)` on the
    // class's line, those only read after `reads`.
    std::map<std::string, std::map<std::string, std::pair<bool, std::string>>> byOwner;
    size_t written = 0, read = 0;
    for (const auto& [d, e] : effects)
    {
      bool member = d->parent && d->parent->kind == NodeKind::ClassDecl;
      std::string full = this->qualified(d);
      size_t colons = member ? full.rfind("::") : std::string::npos;
      (e.written ? written : read) += 1;
      std::string how;
      if (functions)
        how = std::string(e.written ? "written in " : "read in ") + this->qualified(e.in) + "  " + this->pathOf(e.file) + ":" +
              std::to_string(this->lineOf(e.file, e.token));
      else if (size_t n = e.written ? e.writers : e.readers; n > 1)
        how = " (" + std::to_string(n) + ")";
      byOwner[member && colons != std::string::npos ? full.substr(0, colons) : std::string()][member && colons != std::string::npos ? full.substr(colons + 2) : full] =
        {e.written, how};
    }
    std::string out = this->named(found, name) + " writes " + std::to_string(written) + (written == 1 ? " data member or global" : " data members and globals");
    if (reads)
      out += " and only reads " + std::to_string(read);
    out += ", itself and the " + std::to_string(visited.size() - found.size()) + (visited.size() - found.size() == 1 ? " function" : " functions") +
           " it can call" + (maxDepth >= 0 ? " through " + std::to_string(maxDepth) + (maxDepth == 1 ? " call" : " calls") + " or fewer" : "") +
           " (a virtual call: every override; the destructors it runs too)";
    bool counts = false;
    for (const auto& [owner, names] : byOwner)
      for (const auto& [own, how] : names)
        counts = counts || (!functions && !how.second.empty());
    if (counts)
      out += "; (N): in N functions";
    size_t shown = 0, left = 0;
    for (const auto& [owner, names] : byOwner)
    {
      if (shown >= limit)
      {
        left += names.size();
        continue;
      }
      out += "\n" + (owner.empty() ? std::string("globals") : owner);
      if (functions)
      {
        for (const auto& [own, how] : names)
          if (shown++ < limit)
            out += "\n  " + own + "  " + how.second;
          else
            ++left;
        continue;
      }
      // (written, then only read)
      std::string line[2];
      for (const auto& [own, how] : names)
        if (shown++ < limit)
          line[how.first] += (line[how.first].empty() ? "" : ", ") + own + how.second;
        else
          ++left;
      out += ": " + line[1] + (line[0].empty() ? "" : (line[1].empty() ? "reads " : "; reads ") + line[0]);
    }
    if (left)
      out += "\n... " + std::to_string(left) + " more (limit shows more)";
    if (beyond)
      out += "\ncalls deeper than depth " + std::to_string(maxDepth) + ", not followed (" + std::to_string(beyond) + ")";
    out += this->cannotFollow(unfollowed, "whose target may write anything");
    if (!bodiless.empty())
    {
      std::set<std::string> names;
      for (Decl* d : bodiless)
        names.insert(this->qualified(d));
      out += "\nfunctions it can call that have no body here (" + std::to_string(names.size()) + "): imported C, built in or declared alone";
      size_t k = 0;
      for (const std::string& n : names)
      {
        if (k++ == 20)
        {
          out += "\n  ... " + std::to_string(names.size() - 20) + " more";
          break;
        }
        out += "\n  " + n;
      }
    }
    return out + this->errorsNote();
  }

  // ---- what a function calls (callees, path) ----

  struct CallStep
  {
    Decl* by = nullptr;            // the function whose code calls it (null: one of those named)
    const ParsedFile* file = nullptr;
    uint32_t token = 0;            // where it is called
    Decl* overrides = nullptr;     // the virtual function called there, when this is an override that call may run
    int64_t depth = 0;
    bool body = true;
  };

  struct CallWalk
  {
    std::unordered_map<Decl*, CallStep> steps;
    std::vector<Decl*> order; // as reached, breadth first: those named, then what they call
    size_t beyond = 0;
    std::vector<std::tuple<Decl*, const ParsedFile*, uint32_t>> unfollowed;
    Decl* hit = nullptr;
  };

  // The functions reached from some through the calls that can be followed, breadth first, each with the call that
  // reached it first; it ends where one of until is reached, when given.
  CallWalk walkCalls(Calls& calls, const std::vector<Decl*>& from, int64_t maxDepth, const std::unordered_set<Decl*>* until)
  {
    CallWalk walk;
    std::deque<Decl*> pending;
    for (Decl* d : from)
      if (Decl* c = calls.canonical(d); walk.steps.emplace(c, CallStep{}).second)
      {
        walk.order.push_back(c);
        pending.push_back(c);
      }
    while (!pending.empty() && !walk.hit)
    {
      Decl* function = pending.front();
      pending.pop_front();
      int64_t depth = walk.steps[function].depth;
      FunctionDecl* defined = calls.bodyOf(function);
      if (!defined)
      {
        walk.steps[function].body = false;
        continue;
      }
      calls.each(defined, [&](Decl* callee, const ParsedFile* f, uint32_t token, Decl* overrides)
      {
        if (!callee || callee->kind != NodeKind::FunctionDecl || walk.hit)
          return;
        callee = calls.canonical(callee);
        if (walk.steps.count(callee))
          return;
        if (maxDepth >= 0 && depth + 1 > maxDepth)
        {
          ++walk.beyond;
          return;
        }
        walk.steps.emplace(callee, CallStep{function, f, token, overrides, depth + 1, true});
        walk.order.push_back(callee);
        pending.push_back(callee);
        if (until && until->count(callee))
          walk.hit = callee;
      }, [](const Occurrence&, Decl*) {}, [&](const ParsedFile* f, uint32_t token) { walk.unfollowed.push_back({function, f, token}); });
    }
    return walk;
  }

  // The calls a walk could not follow, as an answer lists them.
  std::string cannotFollow(const std::vector<std::tuple<Decl*, const ParsedFile*, uint32_t>>& unfollowed, const char* why)
  {
    if (unfollowed.empty())
      return std::string();
    std::set<std::string> rows;
    for (const auto& [in, file, token] : unfollowed)
    {
      size_t at = this->lineOf(file, token);
      rows.insert(this->qualified(in) + "  " + this->pathOf(file) + ":" + std::to_string(at) + ": " + this->lineText(file, at, 100));
    }
    std::string out = "\ncalls it cannot follow (" + std::to_string(rows.size()) + "): through a function pointer or a std::Function, " + why;
    size_t k = 0;
    for (const std::string& row : rows)
    {
      if (k++ == 20)
      {
        out += "\n  ... " + std::to_string(rows.size() - 20) + " more";
        break;
      }
      out += "\n  " + row;
    }
    return out;
  }

  // The functions of a name, for a tool that is of functions alone; empty, with error, when it names anything else.
  std::vector<Decl*> functionsNamed(const char* tool, const std::string& name, int64_t line, std::string& error)
  {
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    for (Decl* d : found)
      if (d->kind != NodeKind::FunctionDecl)
      {
        error = std::string(tool) + ": of a function, not " + this->title(d) + "  " + this->place(d);
        return {};
      }
    return found;
  }

  // The functions a function calls, to a depth (1: its own code's), each once, by depth.
  std::string callees(const std::string& name, int64_t line, size_t limit, int64_t maxDepth, std::string& error)
  {
    std::vector<Decl*> found = this->functionsNamed("callees", name, line, error);
    if (found.empty())
      return std::string();
    Calls calls(*this);
    CallWalk walk = this->walkCalls(calls, found, maxDepth, nullptr);
    std::map<int64_t, std::vector<std::string>> byDepth;
    size_t count = 0;
    for (Decl* d : walk.order)
    {
      const CallStep& step = walk.steps[d];
      if (!step.by)
        continue;
      ++count;
      std::string row = this->qualified(d) + "  " + this->place(d) + "  (called " + (step.depth > 1 ? "in " + this->qualified(step.by) + " " : "") + "at " +
                        this->pathOf(step.file) + ":" + std::to_string(this->lineOf(step.file, step.token));
      if (step.overrides)
        row += ", an override of " + this->qualified(step.overrides);
      if (!step.body && !(d->flags & DF_Pure))
        row += ", no body here";
      byDepth[step.depth].push_back(row + ")");
    }
    std::string out = this->named(found, name) + " calls " + std::to_string(count) + (count == 1 ? " function" : " functions") +
                      (maxDepth == 1 ? " in its own code" : maxDepth >= 0 ? " through " + std::to_string(maxDepth) + " calls or fewer" : " at any depth") +
                      " (a virtual call: every override; the destructors it runs too)";
    size_t shown = 0;
    for (auto& [depth, rows] : byDepth)
    {
      std::sort(rows.begin(), rows.end());
      if (byDepth.size() > 1 && shown < limit)
        out += "\ndepth " + std::to_string(depth) + " (" + std::to_string(rows.size()) + "):";
      for (const std::string& row : rows)
        if (shown++ < limit)
          out += "\n  " + row;
    }
    if (shown > limit)
      out += "\n... " + std::to_string(shown - limit) + " more (limit shows more)";
    if (walk.beyond)
      out += "\ncalls deeper than depth " + std::to_string(maxDepth) + ", not followed (" + std::to_string(walk.beyond) + ")";
    return out + this->cannotFollow(walk.unfollowed, "whose target is not listed") + this->errorsNote();
  }

  // One shortest chain of calls from a function to another.
  std::string path(const std::string& from, int64_t fromLine, const std::string& to, int64_t toLine, std::string& error)
  {
    std::vector<Decl*> a = this->functionsNamed("path", from, fromLine, error);
    if (a.empty())
      return std::string();
    std::vector<Decl*> b = this->functionsNamed("path", to, toLine, error);
    if (b.empty())
      return std::string();
    Calls calls(*this);
    std::unordered_set<Decl*> targets;
    for (Decl* d : b)
      targets.insert(calls.canonical(d));
    std::string first = this->named(a, from), last = this->named(b, to);
    for (Decl* d : a)
      if (targets.count(calls.canonical(d)))
        return first + " is " + last + ": no call between";
    CallWalk walk = this->walkCalls(calls, a, -1, &targets);
    if (!walk.hit)
    {
      size_t reached = walk.order.size() - a.size();
      return first + " cannot reach " + last + " (through the calls that can be followed: " + std::to_string(reached) +
             (reached == 1 ? " function" : " functions") + " reached, a virtual call's every override and the destructors run among them)" +
             this->cannotFollow(walk.unfollowed, "any of which may call it") + this->errorsNote();
    }
    std::vector<Decl*> chain;
    for (Decl* d = walk.hit; d; d = walk.steps[d].by)
      chain.push_back(d);
    std::reverse(chain.begin(), chain.end());
    std::string out = first + " reaches " + last + " through " + std::to_string(chain.size() - 1) + (chain.size() == 2 ? " call" : " calls") +
                      ", a shortest chain (calls at: the line of the next call):";
    std::vector<FiledRow> rows;
    for (size_t k = 0; k < chain.size(); ++k)
    {
      Decl* d = chain[k];
      const CallStep& step = walk.steps[d];
      std::string head = this->qualified(d) + (step.overrides ? " (an override of " + this->qualified(step.overrides) + ")" : std::string());
      if (k + 1 < chain.size())
      {
        const CallStep& next = walk.steps[chain[k + 1]];
        std::string line = std::to_string(this->lineOf(next.file, next.token));
        head += ", calls at " + (next.file == d->file ? line : this->pathOf(next.file) + ":" + line);
      }
      rows.push_back(this->filedRow(d, head));
    }
    return out + "\n" + byFile(rows, true) + this->errorsNote();
  }

  // ---- the tests of what changed (tests, changed) ----

  // A file of the program by its path (from the project's folder, or absolute); null, with error, when it has none.
  const ParsedFile* fileNamed(const std::string& path, std::string& error)
  {
    std::error_code ec;
    fs::path wanted = fs::path(path).is_absolute() ? fs::path(path) : this->folder / path;
    std::string key = overlayKey(fs::absolute(wanted, ec).lexically_normal());
    for (const ParsedFile* f : this->program.files)
      if (f->tokens && !f->path.empty() && f->path[0] != '<' && overlayKey(fs::absolute(fs::path(f->path), ec).lexically_normal()) == key)
        return f;
    fs::path normal = fs::absolute(wanted, ec).lexically_normal(), relative = normal.lexically_relative(this->folder);
    bool inside = !relative.empty() && relative.begin()->string() != "..";
    if (inside)
      error = relative.generic_string() + " is not a file of the program" + (fs::exists(wanted, ec) ? " (the cell checked does not compile it)" : " (there is no such file)");
    else
      error = normal.generic_string() + " is outside this project (" + this->project() + ")" + (fs::exists(wanted, ec) ? "" : ", and there is no such file");
    return nullptr;
  }

  // The tokens of a file's line (from 1): the first's index and one past the last's (equal: none).
  std::pair<uint32_t, uint32_t> tokensOfLine(const ParsedFile* f, size_t line)
  {
    const LineStarts& starts = this->server.startsOf(f);
    const std::vector<Token>& tokens = *f->tokens;
    if (line == 0 || line > starts.size())
      return {uint32_t(tokens.size()), uint32_t(tokens.size())};
    size_t from = starts[line - 1], to = line < starts.size() ? size_t(starts[line]) : f->text.size() + 1;
    auto before = [](const Token& t, size_t offset) { return t.offset < offset; };
    return {uint32_t(std::lower_bound(tokens.begin(), tokens.end(), from, before) - tokens.begin()),
            uint32_t(std::lower_bound(tokens.begin(), tokens.end(), to, before) - tokens.begin())};
  }

  // The tests that run a function whose code the working tree's files change against a revision. A changed line outside
  // any function (a data member, a global, a class's head) is named, and what it reaches is not guessed at.
  std::string testsChanged(const std::string& rev, size_t limit, std::string& error)
  {
    if (!this->revisionKnown(rev, error))
      return std::string();
    std::string diff, untracked;
    if (this->git({"diff", "--no-color", "--no-ext-diff", "--no-renames", "-U0", "--relative", rev, "--", "*.kpp"}, diff) != 0)
    {
      error = "tests: git could not compare the files with " + rev + ": " + firstLine(diff);
      return std::string();
    }
    this->git({"ls-files", "--others", "--exclude-standard", "--", "*.kpp"}, untracked);
    // Each changed file's changed lines, as the file is now (first, last); removed: a place lines were removed at
    // (the line before them).
    struct Lines
    {
      size_t first, last;
      bool removed;
    };
    std::map<std::string, std::vector<Lines>> changed;
    std::vector<std::string> gone;
    auto eachLine = [](const std::string& text, auto&& f)
    {
      for (size_t from = 0; from < text.size();)
      {
        size_t end = text.find('\n', from);
        std::string line = text.substr(from, end == std::string::npos ? std::string::npos : end - from);
        while (!line.empty() && line.back() == '\r')
          line.pop_back();
        f(line);
        if (end == std::string::npos)
          break;
        from = end + 1;
      }
    };
    std::string current, old;
    eachLine(diff, [&](const std::string& line)
    {
      if (line.compare(0, 6, "--- a/") == 0)
        old = line.substr(6);
      else if (line.compare(0, 6, "+++ b/") == 0)
        current = line.substr(6);
      else if (line == "+++ /dev/null")
      {
        current.clear();
        gone.push_back(old);
      }
      else if (line.compare(0, 3, "@@ ") == 0 && !current.empty())
      {
        size_t plus = line.find(" +");
        if (plus == std::string::npos)
          return;
        size_t first = size_t(strtoull(line.c_str() + plus + 2, nullptr, 10)), count = 1;
        size_t comma = line.find_first_not_of("0123456789", plus + 2);
        if (comma != std::string::npos && line[comma] == ',')
          count = size_t(strtoull(line.c_str() + comma + 1, nullptr, 10));
        changed[current].push_back(count ? Lines{first, first + count - 1, false} : Lines{first, first, true});
      }
    });
    eachLine(untracked, [&](const std::string& line)
    {
      if (!line.empty() && !underBuildDirectory(this->folder, fs::path(line))) // (what a build wrote is no source)
        changed[line].push_back({1, SIZE_MAX, false});
    });
    std::map<std::string, const ParsedFile*> files;
    for (const ParsedFile* f : this->program.files)
      if (f->tokens && !f->path.empty() && f->path[0] != '<')
        files.emplace(this->pathOf(f), f);
    GlobalScope& global = this->global();
    std::vector<Decl*> functions;
    std::unordered_set<Decl*> listed;
    std::vector<std::string> outside, elsewhere;
    for (const auto& [path, ranges] : changed)
    {
      auto known = files.find(path);
      if (known == files.end())
      {
        elsewhere.push_back(path);
        continue;
      }
      const ParsedFile* f = known->second;
      size_t lines = this->server.startsOf(f).size();
      auto functionAt = [&](uint32_t token) -> FunctionDecl* { return token < f->tokens->size() ? enclosingFunction(f->decls, token) : nullptr; };
      auto touched = [&](FunctionDecl* function)
      {
        if (Decl* c = this->server.canonical(global, function); listed.insert(c).second)
          functions.push_back(c);
      };
      for (const Lines& r : ranges)
      {
        if (r.removed)
        {
          // (inside a function when the code before and after the place is one function's)
          uint32_t after = this->tokensOfLine(f, r.first + 1).first;
          FunctionDecl* a = after > 0 ? functionAt(after - 1) : nullptr;
          if (a && a == functionAt(after))
            touched(a);
          else
            outside.push_back(path + ":" + std::to_string(std::max<size_t>(r.first, 1)) + ": lines removed after it");
          continue;
        }
        size_t from = 0, to = 0; // (a run of changed lines outside any function)
        auto flush = [&]
        {
          if (from)
            outside.push_back(path + ":" + lineRange(from, to) + ": " + this->lineText(f, from, 80));
          from = 0;
        };
        for (size_t l = r.first; l <= r.last && l <= lines; ++l)
        {
          auto [first, end] = this->tokensOfLine(f, l);
          if (first == end)
            continue; // (a comment, an empty line)
          FunctionDecl* function = functionAt(first);
          if (FunctionDecl* at = functionAt(end - 1); !function)
            function = at;
          if (function)
          {
            touched(function);
            flush();
            continue;
          }
          from = from ? from : l;
          to = l;
        }
        flush();
      }
    }
    for (const std::string& path : gone)
      outside.push_back(path + ": the file is removed");
    std::string out = std::to_string(functions.size()) + (functions.size() == 1 ? " function's code is" : " functions' code is") + " changed in the files as they are now against " +
                      rev + (functions.empty() ? "" : ":");
    std::vector<std::string> rows;
    for (Decl* d : functions)
      rows.push_back(this->title(d) + "  " + this->place(d));
    std::sort(rows.begin(), rows.end());
    for (size_t k = 0; k < rows.size() && k < 30; ++k)
      out += "\n  " + rows[k];
    if (rows.size() > 30)
      out += "\n  ... " + std::to_string(rows.size() - 30) + " more";
    if (!outside.empty())
    {
      out += "\nchanged outside any function (" + std::to_string(outside.size()) + "), whose tests are not looked for: tests of what is declared there gives them";
      for (size_t k = 0; k < outside.size() && k < 20; ++k)
        out += "\n  " + outside[k];
      if (outside.size() > 20)
        out += "\n  ... " + std::to_string(outside.size() - 20) + " more";
    }
    if (!elsewhere.empty())
    {
      out += "\nchanged files the program checked does not compile (" + std::to_string(elsewhere.size()) + "):";
      for (size_t k = 0; k < elsewhere.size() && k < 10; ++k)
        out += " " + elsewhere[k];
      if (elsewhere.size() > 10)
        out += " ...";
    }
    if (functions.empty())
      return out + this->errorsNote();
    return out + "\n" + this->testsReaching(functions, "them", std::string(), limit, true);
  }

  // ---- an expression's type (type) ----

  // A type as kpp code writes it: the number types by their kpp names, and a specialisation's class by the arguments its
  // declaration writes (Pair<bool>; a partial one's with its parameters' values), not by its mark in the IR's names.
  std::string typeText(const Ty* t)
  {
    TypeTable& types = this->global().types();
    std::string s = types.toString(t, this->program.symbols, true);
    std::vector<const Ty*> specialisations;
    std::unordered_set<const Ty*> seen;
    std::function<void(const Ty*, int)> collect = [&](const Ty* x, int depth)
    {
      if (!x || depth > 16 || !seen.insert(x).second)
        return;
      if (x->kind == TyKind::Class && x->decl && x->decl->kind == NodeKind::ClassDecl && (x->decl->flags & DF_Specialization))
        specialisations.push_back(types.unqualified(x));
      collect(x->inner, depth + 1);
      for (const Ty* a : x->args)
        collect(a, depth + 1);
    };
    collect(t, 0);
    auto replaceAll = [&](const std::string& from, const std::string& to)
    {
      for (size_t at = 0; !from.empty() && (at = s.find(from, at)) != std::string::npos; at += to.size())
        s.replace(at, from.size(), to);
    };
    // (the outermost first: an inner one's mark is inside an outer one's)
    for (const Ty* c : specialisations)
    {
      auto* spec = static_cast<ClassDecl*>(c->decl);
      if (spec->name.empty() || !spec->file || !spec->file->tokens)
        continue;
      const NamePart& last = spec->name.last();
      uint32_t low = UINT32_MAX, high = 0;
      for (Node* a : last.templateArgs)
        forEachNode(a, [&](Node* x) { low = std::min(low, x->token), high = std::max(high, x->token); });
      if (low == UINT32_MAX)
        continue;
      // (the last argument's tokens that are no node's, T*'s star: up to the `>` that closes the arguments)
      const std::vector<Token>& specTokens = *spec->file->tokens;
      std::string closed; // (`Pair<Box<i32>>`'s last `>>` closes one inner list and the arguments)
      for (int angles = 0; high + 1 < specTokens.size();)
      {
        std::string_view next = std::string_view(spec->file->text).substr(specTokens[high + 1].offset, specTokens[high + 1].length);
        int closes = next == ">" ? 1 : next == ">>" ? 2 : 0;
        if (closes > angles)
        {
          closed = std::string(size_t(angles), '>');
          break;
        }
        angles += next == "<" ? 1 : -closes;
        ++high;
      }
      std::string written = this->qualified(spec) + "<" + spelled(spec->file, low, high, 200) + closed + ">";
      for (size_t i = 0; i < spec->templateParams.size() && i < c->args.size(); ++i)
        written += std::string(i ? ", " : " (") + declarationName(spec->templateParams[i], *this->program.symbols) + " = " + this->typeText(c->args[i]) +
                   (i + 1 == std::min(spec->templateParams.size(), c->args.size()) ? ")" : "");
      replaceAll(types.toString(c, this->program.symbols, true), written);
    }
    // (whole words only: int32 in Point3int32 is no type)
    static const std::pair<const char*, const char*> numbers[] = {{"int8", "i8"},   {"int16", "i16"},   {"int32", "i32"},   {"int64", "i64"}, {"uint8", "u8"},
                                                                 {"uint16", "u16"}, {"uint32", "u32"}, {"uint64", "u64"}, {"float", "f32"}, {"double", "f64"}};
    std::string out;
    for (size_t i = 0; i < s.size();)
    {
      auto word = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
      if (!word(s[i]))
      {
        out += s[i++];
        continue;
      }
      size_t end = i;
      while (end < s.size() && word(s[end]))
        ++end;
      std::string w = s.substr(i, end - i);
      bool qualifiedName = (i >= 2 && s[i - 1] == ':' && s[i - 2] == ':') || (end + 1 < s.size() && s[end] == ':' && s[end + 1] == ':');
      for (const auto& [from, to] : numbers)
        if (!qualifiedName && w == from)
        {
          w = to;
          break;
        }
      out += w;
      i = end;
    }
    return out;
  }

  // The types on a file's line: with expr, of the expression so written there; without, of each `auto` local declared
  // and each call made on it. A call, or an operator that calls a function, with the overload it resolved to.
  std::string type(const std::string& place, std::string& error)
  {
    // (FILE:LINE, then the expression's words)
    size_t space = place.find(' ');
    std::string where = place.substr(0, space), expr = space == std::string::npos ? std::string() : place.substr(space + 1);
    size_t colon = where.rfind(':');
    if (colon == std::string::npos || colon + 1 >= where.size() || where.find_first_not_of("0123456789", colon + 1) != std::string::npos)
    {
      error = "type: of a place, FILE:LINE (src/Box.kpp:12), then the expression there when one is meant; not " + where;
      return std::string();
    }
    size_t line = size_t(std::stoull(where.substr(colon + 1)));
    const ParsedFile* f = this->fileNamed(where.substr(0, colon), error);
    if (!f)
      return std::string();
    auto [first, end] = this->tokensOfLine(f, line);
    std::string shown = this->pathOf(f) + ":" + std::to_string(line);
    if (first == end)
    {
      error = shown + " has no code" + (line > this->server.startsOf(f).size() ? " (the file has " + std::to_string(this->server.startsOf(f).size()) + " lines)" : std::string());
      return std::string();
    }
    const std::vector<Token>& tokens = *f->tokens;
    GlobalScope& global = this->global();
    auto spaceless = [](std::string_view text)
    {
      std::string out;
      for (char c : text)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
          out += c;
      return out;
    };
    std::string wanted = spaceless(expr);
    // (where the text from an offset, its spaces aside, has the expression: its end's offset, else none)
    auto endOfExpression = [&](size_t from) -> size_t
    {
      size_t k = 0;
      for (; from < f->text.size() && k < wanted.size(); ++from)
      {
        char c = f->text[from];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
          continue;
        if (c != wanted[k++])
          return std::string::npos;
      }
      return k == wanted.size() ? from : std::string::npos;
    };
    auto typeOf = [&](const Ty* t) { return t && t->isKnown() ? this->typeText(t) : std::string("not known here (a template's own code has its types in its instances)"); };
    auto calls = [&](Decl* callee) { return callee ? "\n    calls " + this->title(callee) + "  " + this->place(callee) : std::string(); };
    auto calleeOf = [&](Node* n) -> Decl*
    {
      switch (n->kind)
      {
      case NodeKind::CallExpr:
      {
        auto* c = static_cast<CallExpr*>(n);
        Decl* d = c->callOperator ? c->callOperator : c->callee ? resolvedOf(c->callee) : nullptr;
        return d && d->kind == NodeKind::FunctionDecl ? d : nullptr;
      }
      case NodeKind::BinaryExpr:
        return static_cast<BinaryExpr*>(n)->call == OperatorCall::Function ? static_cast<BinaryExpr*>(n)->callee : nullptr;
      case NodeKind::UnaryExpr:
        return static_cast<UnaryExpr*>(n)->call == OperatorCall::Function ? static_cast<UnaryExpr*>(n)->callee : nullptr;
      case NodeKind::IndexExpr:
        return static_cast<IndexExpr*>(n)->callee;
      default:
        return nullptr;
      }
    };
    auto extent = [&](Node* n)
    {
      uint32_t low = n->token, high = n->token;
      forEachNode(n, [&](Node* x) { low = std::min(low, x->token), high = std::max(high, x->token); });
      high = std::min<uint32_t>(high, uint32_t(tokens.size() - 1));
      // (a call's closing parenthesis, an index's bracket, is no node's token: the brackets opened are closed)
      int open = 0;
      for (uint32_t i = low; i <= high; ++i)
        if (tokens[i].length == 1)
        {
          char c = f->text[tokens[i].offset];
          open += c == '(' || c == '[' || c == '{' ? 1 : c == ')' || c == ']' || c == '}' ? -1 : 0;
        }
      while (open > 0 && high + 1 < tokens.size())
        if (tokens[++high].length == 1)
        {
          char c = f->text[tokens[high].offset];
          open += c == '(' || c == '[' || c == '{' ? 1 : c == ')' || c == ']' || c == '}' ? -1 : 0;
        }
      return std::pair<uint32_t, uint32_t>(low, high);
    };
    std::vector<std::pair<uint32_t, std::string>> rows; // by token
    // (with an expression: the node of the most tokens its text covers, the first so written on the line)
    Node* best = nullptr;
    uint32_t bestLow = UINT32_MAX, bestHigh = 0;
    forEachNode(f->decls, [&](Node* n)
    {
      if (n->token < first || n->token >= end)
        return;
      if (!wanted.empty())
      {
        if (n->kind < NodeKind::NameExpr)
          return;
        auto [low, high] = extent(n);
        size_t stop = endOfExpression(tokens[low].offset);
        if (stop == std::string::npos || stop < tokens[high].offset + tokens[high].length)
          return;
        if (!best || low < bestLow || (low == bestLow && high > bestHigh))
          best = n, bestLow = low, bestHigh = high;
        return;
      }
      if (n->kind == NodeKind::VariableDecl)
      {
        auto* v = static_cast<VariableDecl*>(n);
        bool placeholder = false;
        if (v->type)
          forEachNode(static_cast<Node*>(v->type), [&](Node* x) { placeholder = placeholder || x->kind == NodeKind::AutoType; });
        if (placeholder && v->templateParams.empty())
          rows.push_back({n->token, "auto " + declarationName(v, *this->program.symbols) + ": " + typeOf(global.typeOfDecl(v))});
        return;
      }
      if (Decl* callee = calleeOf(n))
      {
        auto [low, high] = extent(n);
        rows.push_back({low, spelled(f, low, high, 60) + ": " + typeOf(static_cast<Expr*>(n)->ty) + calls(callee)});
      }
    });
    if (!wanted.empty())
    {
      if (!best)
      {
        error = "type: no expression on " + shown + " is written `" + expr + "` (the line: " + this->lineText(f, line, 120) + ")";
        return std::string();
      }
      return shown + "  " + expr + ": " + typeOf(static_cast<Expr*>(best)->ty) + calls(calleeOf(best)) + this->errorsNote();
    }
    if (rows.empty())
      return shown + " declares no auto local and calls no function (type " + shown + " EXPRESSION gives an expression's type): " + this->lineText(f, line, 120) +
             this->errorsNote();
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string out = shown + "  " + this->lineText(f, line, 120);
    for (const auto& [token, row] : rows)
      out += "\n  " + row;
    return out + this->errorsNote();
  }

  // ---- a class's layout (layout) ----

  // The class type a name means: a class's, an alias's of one, a template's instance as written with its arguments,
  // which is one the program's data members, globals or aliases have. Null, with error, for anything else.
  const Ty* classTypeNamed(const std::string& name, std::string& error)
  {
    GlobalScope& global = this->global();
    TypeTable& types = global.types();
    std::vector<Decl*> found = this->typesLookedUp(name, error);
    if (found.empty())
      return nullptr;
    std::stable_sort(found.begin(), found.end(), [](const Decl* a, const Decl* b) { return (a->file && a->file->isLibrary) < (b->file && b->file->isLibrary); });
    std::string arguments = argumentsWritten(withoutWord(name)), templateError;
    auto complete = [&](const Ty* t) -> const Ty*
    {
      t = t ? types.unqualified(types.stripRef(t)) : nullptr;
      return t && t->kind == TyKind::Class && !t->isBraceList() && t->decl && !types.isDependent(t) ? t : nullptr;
    };
    for (Decl* d : found)
    {
      if (d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty())
        if (const Ty* t = complete(global.typeOfDecl(d)))
          return t;
      if (d->kind != NodeKind::ClassDecl)
        continue;
      Decl* defined = global.definitionOf(d);
      Decl* cls = defined ? defined : d;
      bool inTemplate = false;
      for (Decl* p = cls; p; p = p->parent)
        inTemplate = inTemplate || p->isTemplate || !p->templateParams.empty();
      if (!inTemplate)
        return types.classType(cls, Span<const Ty*>{});
      // An instance: one a declaration of the program has in its type, written as the name is.
      auto spaceless = [](std::string text)
      {
        std::erase_if(text, [](char c) { return c == ' ' || c == '\t'; });
        return text;
      };
      std::string wanted = spaceless(withoutWord(name));
      std::string own = this->qualified(cls);
      const Ty* match = nullptr;
      std::set<std::string> instances;
      std::unordered_set<const Ty*> seen;
      std::function<void(const Ty*, int)> visit = [&](const Ty* t, int depth)
      {
        if (!t || depth > 8 || match || !seen.insert(t).second)
          return;
        if (const Ty* c = complete(t); c && this->qualified(c->decl) == own)
        {
          std::string shown = this->typeText(c), full = types.toString(c, this->program.symbols, true);
          if (!arguments.empty() && (spaceless(shown) == wanted || spaceless(full) == wanted || spaceless(argumentsWritten(shown)) == spaceless(arguments)))
            match = c;
          instances.insert(shown);
        }
        visit(t->inner, depth + 1);
        for (const Ty* a : t->args)
          visit(a, depth + 1);
      };
      this->eachSymbol([&](const Server::Cache::Symbol& s, const std::string&, const std::string&, const std::string&)
      {
        if (match || (s.decl->kind != NodeKind::VariableDecl && s.decl->kind != NodeKind::UsingAliasDecl) || !s.decl->templateParams.empty())
          return;
        visit(global.typeOfDecl(s.decl), 0);
      });
      if (match)
        return match;
      if (!templateError.empty())
        continue; // (the template's other declarations: its specializations)
      templateError = "layout: " + this->qualified(cls) + " is a template (" + this->place(cls) + "), whose layout is an instance's: " +
              (arguments.empty() ? "name one with its arguments" : "the program's data members, globals and aliases have no " + withoutWord(name));
      size_t k = 0;
      for (const std::string& instance : instances)
        if (k++ < 8)
          templateError += std::string(k == 1 ? "; those they have: " : ", ") + instance;
      if (instances.size() > 8)
        templateError += ", ...";
    }
    if (!templateError.empty())
    {
      error = templateError;
      return nullptr;
    }
    error = "layout: " + name + " is a " + this->server.kindWord(found[0]) + " (" + this->place(found[0]) + "), not a class or struct";
    return nullptr;
  }

  // A class's size and alignment, and where each of its parts is: its vtable pointer, its bases and its data members,
  // with the unused bytes after each.
  std::string layout(const std::string& name, std::string& error)
  {
    GlobalScope& global = this->global();
    const Ty* t = this->classTypeNamed(name, error);
    if (!t)
      return std::string();
    std::string shown = this->typeText(t);
    std::optional<GlobalScope::ClassBytes> bytes = global.classBytes(t);
    if (!bytes)
    {
      error = "layout: " + shown + " has no layout here (a class only declared, one that holds itself, or a member whose type is not known)";
      return std::string();
    }
    struct Part
    {
      int64_t offset, size;
      int order;
      std::string text;
    };
    std::vector<Part> parts;
    bool baseHasPointer = false;
    for (const auto& [base, offset] : bytes->bases)
    {
      std::optional<GlobalScope::ClassBytes> b = global.classBytes(base);
      bool empty = b && b->members.empty() && b->bases.empty() && !b->polymorphic && b->size <= 1;
      baseHasPointer = baseHasPointer || (b && b->polymorphic && offset == 0);
      parts.push_back({offset, empty ? 0 : b ? b->size : 0, 1, "base " + this->typeText(base) + (empty ? "  (empty: no bytes of its own)" : b && b->polymorphic ? "  (its vtable pointer first)" : "")});
    }
    if (bytes->polymorphic && !baseHasPointer)
      parts.push_back({0, 8, 0, "vtable pointer"});
    Decl* definition = t->decl;
    TemplateArgs arguments = global.classArgsOf(t);
    std::unordered_set<const Decl*> placed;
    for (const auto& [member, offset] : bytes->members)
    {
      placed.insert(member);
      const Ty* type = nullptr;
      if (member->kind == NodeKind::VariableDecl)
        type = t->args.empty() ? global.typeOfDecl(const_cast<Decl*>(member))
                               : global.typeOfAstIn(static_cast<const VariableDecl*>(member)->type, definition, arguments);
      std::optional<std::pair<int64_t, int64_t>> size = type ? global.fieldSizeAndAlign(type) : std::nullopt;
      parts.push_back({offset, size ? size->first : 0, 2,
                       (type ? this->typeText(type) + " " : std::string()) + declarationName(const_cast<Decl*>(member), *this->program.symbols) + (size ? "" : "  (size not known)")});
    }
    std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return std::tie(a.offset, a.order) < std::tie(b.offset, b.order); });
    std::string out = "class " + shown + "  " + this->place(definition) + ": size " + std::to_string(bytes->size) + ", alignment " + std::to_string(bytes->align);
    // (the code generator's own, when it has laid the class out since the last change: the two must agree)
    if (std::optional<std::pair<uint64_t, uint64_t>> generated = global.classLayout(t);
        generated && (int64_t(generated->first) != bytes->size || int64_t(generated->second) != bytes->align))
      out += "\nnote: the code generator laid it out with size " + std::to_string(generated->first) + ", alignment " + std::to_string(generated->second) +
             ": the offsets below are the front end's, which differ from it (a compiler bug: report it)";
    out += "\n  offset  size";
    int64_t end = 0;
    for (size_t k = 0; k < parts.size(); ++k)
    {
      const Part& p = parts[k];
      end = std::max(end, p.offset + p.size);
      int64_t next = k + 1 < parts.size() ? parts[k + 1].offset : bytes->size;
      std::string offset = std::to_string(p.offset), size = std::to_string(p.size);
      out += "\n  " + std::string(offset.size() < 6 ? 6 - offset.size() : 0, ' ') + offset + "  " + std::string(size.size() < 4 ? 4 - size.size() : 0, ' ') + size + "  " + p.text;
      if (next > end)
        out += "  (then " + std::to_string(next - end) + (next - end == 1 ? " byte" : " bytes") + " of padding)";
    }
    size_t unplaced = 0;
    if (definition->kind == NodeKind::ClassDecl)
      for (Decl* m : static_cast<ClassDecl*>(definition)->members)
        unplaced += m->kind == NodeKind::VariableDecl && !(m->flags & DF_Static) && !placed.count(m);
    if (unplaced)
      out += "\n" + std::to_string(unplaced) + (unplaced == 1 ? " data member has" : " data members have") +
             " no offset of its own (a bit field, in its storage unit; a member that is absent in this configuration)";
    return out + this->errorsNote();
  }

  // ---- edits by name (replace, insertAfter) ----

  static bool writeText(const fs::path& path, const std::string& text)
  {
    FILE* file = host::openFile(path, "wb");
    bool written = file && fwrite(text.data(), 1, text.size(), file) == text.size();
    if (file)
      written = fclose(file) == 0 && written;
    noteFileWritten(path);
    return written;
  }

  // Where a text holds old between offsets a and b: each place's first offset and one past its end. Loose: with the
  // leading whitespace of old's lines aside, a place whose first line has only whitespace before it starting at that
  // line's start (wholeLines), and indent the columns the file's first line of it is indented more than old's.
  struct TextMatch
  {
    size_t from = 0, to = 0;
    int64_t indent = 0;
    bool wholeLines = false;
  };
  static std::vector<TextMatch> textMatches(std::string_view text, size_t a, size_t b, const std::string& old, bool loose)
  {
    std::vector<TextMatch> out;
    if (old.empty())
      return out;
    if (!loose)
    {
      for (size_t k = text.find(old, a); k != std::string::npos && k + old.size() <= b; k = text.find(old, k + 1))
        out.push_back({k, k + old.size()});
      return out;
    }
    std::vector<std::string> lines;
    std::vector<size_t> indents;
    for (size_t at = 0;;)
    {
      size_t end = old.find('\n', at);
      std::string l = old.substr(at, end == std::string::npos ? std::string::npos : end - at);
      if (!l.empty() && l.back() == '\r')
        l.pop_back();
      size_t lead = std::min(l.find_first_not_of(" \t"), l.size());
      indents.push_back(lead);
      lines.push_back(l.substr(lead));
      if (end == std::string::npos)
        break;
      at = end + 1;
    }
    for (size_t k = text.find(lines[0], a); k != std::string::npos && k + lines[0].size() <= b; k = text.find(lines[0], k + 1))
    {
      size_t lineStart = k;
      while (lineStart > a && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t'))
        --lineStart;
      TextMatch match;
      match.wholeLines = lineStart == a || text[lineStart - 1] == '\n';
      match.from = match.wholeLines ? lineStart : k;
      bool indented = match.wholeLines && !lines[0].empty();
      if (indented)
        match.indent = int64_t(k - lineStart) - int64_t(indents[0]);
      size_t at = k + lines[0].size();
      bool held = true;
      for (size_t i = 1; held && i < lines.size(); ++i)
      {
        if (at < b && text[at] == '\r')
          ++at;
        if (at >= b || text[at] != '\n')
        {
          held = false;
          break;
        }
        size_t start = ++at;
        // (an empty last line is old's line break: the next line's indentation is not old's)
        if (i + 1 < lines.size() || !lines[i].empty())
          while (at < b && (text[at] == ' ' || text[at] == '\t'))
            ++at;
        held = at + lines[i].size() <= b && text.compare(at, lines[i].size(), lines[i]) == 0;
        if (held && !indented && !lines[i].empty())
        {
          match.indent = int64_t(at - start) - int64_t(indents[i]);
          indented = true;
        }
        at += lines[i].size();
      }
      match.to = at;
      if (held && (out.empty() || out.back().to != at))
        out.push_back(match);
    }
    return out;
  }

  // A text with its lines moved by columns (spaces added, or leading whitespace removed), its first line only when
  // first; empty lines as they are.
  static std::string reindented(const std::string& text, int64_t columns, bool first)
  {
    if (!columns)
      return text;
    std::string out;
    for (size_t at = 0, n = 0;; ++n)
    {
      size_t end = text.find('\n', at);
      std::string l = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
      if ((n || first) && l.find_first_not_of(" \t\r") != std::string::npos)
      {
        if (columns > 0)
          l.insert(0, size_t(columns), ' ');
        else
          l.erase(0, std::min(l.find_first_not_of(" \t"), size_t(-columns)));
      }
      out += l;
      if (end == std::string::npos)
        break;
      out += '\n';
      at = end + 1;
    }
    return out;
  }

  // Why old is not in a declaration's lines: the first of old's lines no line there holds, with the line most like it.
  std::string nearestLine(const ParsedFile* f, size_t first, size_t last, const std::string& old)
  {
    auto trimmed = [](std::string s)
    {
      size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
      return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    auto cut = [](const std::string& s) { return s.size() > 120 ? s.substr(0, 117) + "..." : s; };
    // (edit distance, of at most 300 characters each)
    auto distance = [](std::string_view x, std::string_view y)
    {
      x = x.substr(0, 300), y = y.substr(0, 300);
      std::vector<size_t> row(y.size() + 1), next(y.size() + 1);
      for (size_t j = 0; j <= y.size(); ++j)
        row[j] = j;
      for (size_t i = 1; i <= x.size(); ++i)
      {
        next[0] = i;
        for (size_t j = 1; j <= y.size(); ++j)
          next[j] = std::min({row[j] + 1, next[j - 1] + 1, row[j - 1] + (x[i - 1] != y[j - 1])});
        std::swap(row, next);
      }
      return row[y.size()];
    };
    std::vector<std::string> here;
    for (size_t l = first; l <= last; ++l)
      here.push_back(trimmed(this->rawLine(f, l)));
    for (size_t at = 0; at <= old.size();)
    {
      size_t end = old.find('\n', at);
      std::string wanted = trimmed(old.substr(at, end == std::string::npos ? std::string::npos : end - at));
      at = end == std::string::npos ? old.size() + 1 : end + 1;
      if (wanted.empty() || std::any_of(here.begin(), here.end(), [&](const std::string& h) { return h.find(wanted) != std::string::npos; }))
        continue;
      size_t best = 0, bestDistance = SIZE_MAX;
      for (size_t k = 0; k < here.size(); ++k)
        if (size_t dist = distance(wanted, here[k]); dist < bestDistance)
          best = k, bestDistance = dist;
      // (a line that differs in more than half its characters is no hint)
      return "; old's line `" + cut(wanted) + "` is in none of them" +
             (bestDistance * 2 <= wanted.size() ? ", the nearest: " + std::to_string(first + best) + " `" + cut(here[best]) + "`" : std::string());
    }
    return "; each of old's lines is there, but not one after another as old has them";
  }

  // The one writer of the edits by name: a file's changed text written when it parses as well as it did (a file's own
  // errors, if any, are not the new text's), else nothing written and error says why.
  bool writeChecked(const std::string& tool, const std::string& shownPath, const fs::path& path, const std::string& current, const std::string& changed,
                    std::string& error)
  {
    if (std::unique_ptr<RevisionFile> parsed = this->parsedAlone(shownPath, changed); parsed->errors && parsed->errors > this->parsedAlone(shownPath, current)->errors)
    {
      error = tool + ": " + shownPath + " would not parse with the new text, nothing written: ";
      if (parsed->parsed.diagnostics.empty())
        error += "the lexer reports an error";
      else
      {
        const auto& first = parsed->parsed.diagnostics.front();
        uint32_t token = std::min<uint32_t>(first.token, uint32_t(parsed->tokens.size() - 1));
        error += "line " + std::to_string(Queries{this->server, parsed->program, this->folder}.lineOf(&parsed->parsed, token)) + ": " + first.message;
      }
      return false;
    }
    if (!writeText(path, changed))
    {
      error = "could not write " + path.generic_string() + ": nothing written";
      return false;
    }
    return true;
  }

  // Writes a declaration's file with new text in place of the declaration (replace: the lines body shows, its comment
  // too) or after its last line (insertAfter), when the file still parses with it; else nothing is written. The answer
  // is the new text's lines. remove (replace with an empty text): the lines go, with an empty line beside them where
  // two would be left.
  // edit: the one place old is at in those lines gets the new text instead (text; empty: old is removed). Of several
  // declarations so named, the one old is in. Where old is not, it is looked for with its lines' leading whitespace
  // aside (as copied from an answer that indents otherwise), and the new text moved as far as the file's lines are.
  std::string edit(const std::string& tool, const std::string& name, int64_t line, std::string text, const std::string& from, std::string& error,
                   std::string old = std::string(), const std::string& oldFrom = std::string(), bool remove = false)
  {
    bool replace = tool == "replace", inside = tool == "edit";
    remove = replace && remove && text.empty() && from.empty();
    if (inside ? !text.empty() && !from.empty() : text.empty() == from.empty() && !remove)
    {
      error = inside ? "edit: the new text is new, or newFrom, a file that holds it (one of them)"
                     : tool + " needs the new text: text, or from, a file that holds it (one of them)";
      return std::string();
    }
    if (inside && old.empty() == oldFrom.empty())
    {
      error = "edit needs the old text: old, or oldFrom, a file that holds it (one of them)";
      return std::string();
    }
    if (!from.empty() && !readFile(fs::path(from), text))
    {
      error = tool + ": could not read " + fs::path(from).generic_string();
      return std::string();
    }
    if (!oldFrom.empty() && !readFile(fs::path(oldFrom), old))
    {
      error = tool + ": could not read " + fs::path(oldFrom).generic_string();
      return std::string();
    }
    std::vector<Decl*> found = this->atLine(this->lookup(name, error), line, name, error);
    if (found.empty())
      return std::string();
    std::vector<Decl*> now;
    for (Decl* d : found)
    {
      Decl* defined = this->global().definitionOf(d);
      Decl* shown = defined && hasTokens(defined) ? defined : d;
      if (hasTokens(shown) && shown->kind != NodeKind::NamespaceDecl && std::find(now.begin(), now.end(), shown) == now.end())
        now.push_back(shown);
    }
    // (a text with a file's line endings; one from a file without the line break that ends the file)
    auto asInFile = [](const std::string& s, bool fromFile, const std::string& ending)
    {
      std::string out;
      for (size_t k = 0; k < s.size(); ++k)
        if (s[k] == '\n')
          out += ending;
        else if (s[k] != '\r' || k + 1 >= s.size() || s[k + 1] != '\n')
          out += s[k];
      if (fromFile && out.size() >= ending.size() && out.compare(out.size() - ending.size(), ending.size(), ending) == 0)
        out.erase(out.size() - ending.size());
      return out;
    };
    auto endingOf = [](const ParsedFile* f) { return std::string(f->text.find("\r\n") != std::string::npos ? "\r\n" : "\n"); };
    // (where old is in a declaration's lines, as body shows them)
    auto occurrences = [&](Decl* x, bool loose)
    {
      size_t first = 0, last = 0;
      this->linesOf(x, first, last);
      const LineStarts& lineStarts = this->server.startsOf(x->file);
      auto offset = [&](size_t l) { return l - 1 < lineStarts.size() ? size_t(lineStarts[l - 1]) : x->file->text.size(); };
      return textMatches(x->file->text, offset(this->commentStart(x->file, first)), offset(last + 1), asInFile(old, !oldFrom.empty(), endingOf(x->file)), loose);
    };
    // (of several so named, the one old is in: exactly, else loosely)
    if (inside && now.size() > 1)
    {
      std::vector<Decl*> holding;
      for (int loose = 0; loose < 2 && holding.empty(); ++loose)
        for (Decl* x : now)
          if (!occurrences(x, loose).empty())
            holding.push_back(x);
      if (holding.size() == 1)
        now = holding;
    }
    if (now.size() != 1)
    {
      error = now.empty() ? tool + ": " + name + " has no text of its own" : std::to_string(now.size()) + " declarations are named " + name + ": line picks one";
      for (Decl* d : now)
        error += "\n  " + this->title(d) + "  " + this->place(d);
      return std::string();
    }
    Decl* d = now[0];
    const ParsedFile* f = d->file;
    std::string shownPath = this->pathOf(f);
    if (fs::path(shownPath).is_absolute())
    {
      error = tool + ": " + shownPath + " is outside the project (" + this->project() + "): not written";
      return std::string();
    }
    std::error_code ec;
    fs::path path = fs::absolute(fs::path(f->path), ec);
    std::string current;
    if (!readFile(path, current) || current != f->text)
    {
      error = shownPath + " changed since the program was checked: nothing written (ask again)";
      return std::string();
    }
    size_t firstLine = 0, lastLine = 0;
    this->linesOf(d, firstLine, lastLine);
    size_t start = replace ? this->commentStart(f, firstLine) : lastLine + 1;
    const LineStarts& starts = this->server.startsOf(f);
    auto offsetOfLine = [&](size_t l) { return l - 1 < starts.size() ? size_t(starts[l - 1]) : current.size(); };
    // (the text's lines, each ended as the file's are)
    std::string ending = endingOf(f), lines;
    if (inside)
    {
      text = asInFile(text, !from.empty(), ending);
      size_t first = this->commentStart(f, firstLine);
      bool loose = false;
      std::vector<TextMatch> at = occurrences(d, false);
      if (at.empty())
        at = occurrences(d, loose = true);
      if (at.size() != 1)
      {
        error = "edit: the old text " + (at.size() ? "occurs " + std::to_string(at.size()) + " times" : std::string("does not occur")) +
                (loose && at.size() ? " (its lines' leading whitespace aside)" : "") + " in " + this->title(d) + " (" + shownPath + ", lines " +
                lineRange(first, lastLine) + ", as body shows them): nothing written" +
                (at.size() ? "; give more of the text around the one meant" : this->nearestLine(f, first, lastLine, asInFile(old, !oldFrom.empty(), ending)));
        return std::string();
      }
      const TextMatch& match = at[0];
      if (loose)
        text = reindented(text, match.indent, match.wholeLines);
      std::string changed = current.substr(0, match.from) + text + current.substr(match.to);
      if (!this->writeChecked(tool, shownPath, path, current, changed, error))
        return std::string();
      size_t from1 = starts.line(uint32_t(match.from)), to1 = starts.line(uint32_t(match.to - 1));
      size_t now = from1 + size_t(std::count(text.begin(), text.end(), '\n'));
      return "edited " + this->title(d) + " in " + shownPath + ": " + (from1 == to1 ? "line " : "lines ") + lineRange(from1, to1) +
             (now == to1 ? (from1 == to1 ? " is changed" : " are changed") : (from1 == to1 ? " is now " : " are now ") + lineRange(from1, now)) +
             (!loose ? std::string()
              : match.indent ? "; old matched with its lines' leading whitespace aside, and the new text moved " + std::to_string(std::abs(match.indent)) +
                                   (match.indent > 0 ? " columns right as the file has it" : " columns left as the file has it")
                             : std::string("; old matched with its lines' leading whitespace aside"));
    }
    if (remove)
    {
      // (an empty line of the two around it goes too: never two empty lines, none after `{` or before `}`)
      auto blank = [&](size_t l) { return l >= 1 && l <= starts.size() && this->rawLine(f, l).find_first_not_of(" \t") == std::string::npos; };
      auto trimmedLine = [&](size_t l)
      {
        std::string s = l >= 1 && l <= starts.size() ? this->rawLine(f, l) : std::string();
        size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
      };
      size_t first = start, last = lastLine;
      std::string before = trimmedLine(start - 1), after = trimmedLine(lastLine + 1);
      if (blank(lastLine + 1) && (start == 1 || blank(start - 1) || (!before.empty() && before.back() == '{')))
        ++last;
      else if (blank(start - 1) && (lastLine >= starts.size() || (!after.empty() && after[0] == '}')))
        --first;
      std::string changed = current.substr(0, offsetOfLine(first)) + current.substr(offsetOfLine(last + 1));
      if (!this->writeChecked(tool, shownPath, path, current, changed, error))
        return std::string();
      std::string stays;
      for (Decl* x : found)
        if (x != d && hasTokens(x) && this->global().definitionOf(x) == d)
          stays = "; its declaration at " + this->place(x) + " stays";
      return "removed " + this->title(d) + " from " + shownPath + ": " + (first == last ? "line " : "lines ") + lineRange(first, last) + stays;
    }
    size_t count = 0;
    for (size_t at = 0; at <= text.size();)
    {
      size_t end = text.find('\n', at);
      std::string l = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
      if (!l.empty() && l.back() == '\r')
        l.pop_back();
      if (end == std::string::npos && l.empty())
        break;
      lines += l + ending;
      ++count;
      if (end == std::string::npos)
        break;
      at = end + 1;
    }
    if (!count)
    {
      error = tool + ": the new text is empty";
      return std::string();
    }
    size_t a = offsetOfLine(start), b = replace ? offsetOfLine(lastLine + 1) : a;
    std::string changed = current.substr(0, a);
    if (!changed.empty() && changed.back() != '\n')
      changed += ending;
    changed += lines + current.substr(b);
    if (!this->writeChecked(tool, shownPath, path, current, changed, error))
      return std::string();
    if (replace)
      return "replaced " + this->title(d) + " in " + shownPath + ": lines " + lineRange(start, lastLine) + " are now " + lineRange(start, start + count - 1);
    return "inserted after " + this->title(d) + " in " + shownPath + (count == 1 ? ": line " : ": lines ") + lineRange(start, start + count - 1);
  }

  // What a client's last check found, kept to say what changed since: each diagnostic's file, line and message's hash.
  struct Checked
  {
    std::string path;
    size_t line;
    size_t hash;
  };

  // A diagnostic as check lists it; outside: its file is not in the project's folder (the standard library's).
  struct Shown
  {
    std::string path;
    size_t line, column;
    int severity;
    std::string message;
    bool outside;
  };

  static std::string countOf(size_t n, const char* word) { return std::to_string(n) + " " + word + (n == 1 ? "" : "s"); }

  // Diagnostics (which: their indices) by message, since one mistake often breaks many places with one message: a
  // message of one place on a line of its own, `path:line:column: severity: message`; of several, the message once with
  // its count, then its places by file, at most PER_FILE of each. The message's last `(in FUNCTION)`, which differs
  // between places, goes with each place. A note goes with the diagnostic before it. The project's own files come before
  // those outside it (the standard library's), and the messages with a place in the project first. limit: the places
  // listed in all.
  static std::string grouped(const std::vector<Shown>& all, const std::vector<size_t>& which, size_t limit, const std::string& indent)
  {
    static constexpr size_t PER_FILE = 5;
    struct Item
    {
      size_t at;
      std::string where;
      std::vector<size_t> notes;
    };
    struct Group
    {
      int severity;
      std::string message;
      std::vector<Item> items;
      bool inProject = false;
    };
    std::vector<Group> groups;
    std::map<std::pair<int, std::string>, size_t> groupOf;
    // (the group and item a note right after it goes with)
    size_t lastGroup = SIZE_MAX, lastItem = 0;
    for (size_t k = 0; k < which.size(); ++k)
    {
      const Shown& d = all[which[k]];
      if (d.severity == 3 && lastGroup != SIZE_MAX && which[k - 1] + 1 == which[k] && all[which[k - 1]].path == d.path)
      {
        groups[lastGroup].items[lastItem].notes.push_back(which[k]);
        continue;
      }
      std::string message = d.message, where;
      if (size_t in = message.rfind(" (in "); in != std::string::npos && message.back() == ')')
        where = message.substr(in + 1), message.erase(in);
      auto [it, fresh] = groupOf.emplace(std::make_pair(d.severity, message), groups.size());
      if (fresh)
        groups.push_back({d.severity, message, {}});
      Group& g = groups[it->second];
      g.items.push_back({which[k], where, {}});
      g.inProject = g.inProject || !d.outside;
      lastGroup = d.severity == 3 ? SIZE_MAX : it->second;
      lastItem = g.items.size() - 1;
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.inProject > b.inProject; });
    auto severityWord = [](int severity) { return severity == 1 ? "error" : severity == 2 ? "warning" : "note"; };
    auto place = [&](const Shown& d) { return std::to_string(d.line) + (d.column ? ":" + std::to_string(d.column) : ""); };
    // (a note in the file of its diagnostic by its line alone)
    auto notesOf = [&](const Item& item, const std::string& at)
    {
      std::string out;
      for (size_t n : item.notes)
        out += "\n" + at + "note: " + (all[n].path == all[item.at].path ? std::string() : all[n].path + ":") + place(all[n]) + ": " + all[n].message;
      return out;
    };
    std::string out;
    size_t listed = 0, total = 0;
    for (const Group& g : groups)
      total += g.items.size();
    for (const Group& g : groups)
    {
      if (listed >= limit)
        break;
      if (g.items.size() == 1)
      {
        const Item& item = g.items[0];
        const Shown& d = all[item.at];
        out += "\n" + indent + d.path + ":" + place(d) + ": " + severityWord(g.severity) + ": " + d.message + notesOf(item, indent + "  ");
        ++listed;
        continue;
      }
      out += "\n" + indent + countOf(g.items.size(), severityWord(g.severity)) + ": " + g.message;
      std::vector<std::string> files;
      std::map<std::string, std::vector<const Item*>> of;
      for (bool outside : {false, true})
        for (const Item& item : g.items)
          if (all[item.at].outside == outside)
          {
            auto& list = of[all[item.at].path];
            if (list.empty())
              files.push_back(all[item.at].path);
            list.push_back(&item);
          }
      for (const std::string& file : files)
      {
        if (listed >= limit)
          break;
        const auto& items = of[file];
        out += "\n" + indent + "  " + file;
        size_t k = 0;
        for (; k < items.size() && k < PER_FILE && listed < limit; ++k, ++listed)
          out += "\n" + indent + "    " + place(all[items[k]->at]) + (items[k]->where.empty() ? "" : " " + items[k]->where) +
                 notesOf(*items[k], indent + "      ");
        if (k < items.size())
          out += "\n" + indent + "    ... " + std::to_string(items.size() - k) + " more in this file";
        total -= items.size() - k;
      }
    }
    if (listed < total)
      out += "\n" + indent + "... " + std::to_string(total - listed) + " more";
    return out;
  }

  // last: this client's last check's, null for none (its first); now: this one's, for its next. With last, the answer is
  // what is new since and what is gone, a diagnostic that only moved to another line being neither. limit: the
  // diagnostics listed (`kpp fix` reads them all). flat: a line each, `path:line:column: severity: message`, as `kpp fix`
  // reads them; else grouped by message.
  std::string check(size_t limit = 200, const std::vector<Checked>* last = nullptr, std::vector<Checked>* now = nullptr, bool flat = false)
  {
    const Server& s = this->server;
    // (the folder by its name and branch: a session asking about another checkout's sees which answered)
    std::string cell;
    if (!s.explicitArguments.empty())
      cell = "the sources given";
    else if (s.activeCell.empty())
      cell = "the folder's files (no build.kpp)";
    else
      cell = s.project.target.empty() ? s.project.configuration : "target " + s.project.target + ", " + s.project.configuration;
    bool tests = std::find(s.checkArguments.begin(), s.checkArguments.end(), "--tests") != s.checkArguments.end();
    std::string branch = branchOf(this->folder);
    std::string folderName = this->folder.filename().empty() ? this->folder.parent_path().filename().string() : this->folder.filename().string();
    std::vector<std::string> rows;
    std::vector<Shown> shown;
    std::vector<Checked> found;
    size_t errors = 0, warnings = 0;
    for (const auto& [key, entry] : s.checkedDiagnostics)
    {
      std::string path = entry.first.string();
      bool outside = false;
      if (!entry.first.empty())
      {
        std::error_code ec;
        fs::path p = fs::absolute(entry.first, ec).lexically_normal();
        fs::path relative = p.lexically_relative(this->folder);
        outside = relative.empty() || relative.begin()->string() == "..";
        path = outside ? p.generic_string() : relative.generic_string();
      }
      for (const Diagnostic& d : entry.second)
      {
        errors += d.severity == 1;
        warnings += d.severity == 2;
        rows.push_back(path + ":" + std::to_string(d.line) + (d.column ? ":" + std::to_string(d.column) : "") + ": " +
                       (d.severity == 1 ? "error" : d.severity == 2 ? "warning" : "note") + ": " + d.message);
        shown.push_back({path, d.line, d.column, d.severity, d.message, outside});
        found.push_back({path, size_t(d.line), std::hash<std::string>()(std::to_string(d.severity) + d.message)});
      }
    }
    std::string out = "checked " + cell + (tests ? " with tests" : "") + " in " + folderName + (branch.empty() ? "" : " (branch " + branch + ")") + ": ";
    if (now)
      *now = found;
    if (rows.empty() && !s.shownFailure.empty())
      return out + "the check failed with no diagnostic: " + s.shownFailure;
    if (rows.empty() || (!errors && !warnings))
      out += "no errors";
    else
      out += errors && warnings ? countOf(errors, "error") + ", " + countOf(warnings, "warning") : errors ? countOf(errors, "error") : countOf(warnings, "warning");
    if (last)
    {
      // (by file and message, each as often as it is there)
      auto key = [](const Checked& c) { return std::pair<std::string, size_t>(c.path, c.hash); };
      std::map<std::pair<std::string, size_t>, int64_t> before;
      for (const Checked& c : *last)
        ++before[key(c)];
      std::vector<size_t> fresh;
      for (size_t k = 0; k < found.size(); ++k)
        if (--before[key(found[k])] < 0)
          fresh.push_back(k);
      std::map<std::pair<std::string, size_t>, int64_t> left;
      for (const auto& [k, n] : before)
        if (n > 0)
          left[k] = n;
      std::vector<const Checked*> gone;
      for (const Checked& c : *last)
        if (auto it = left.find(key(c)); it != left.end() && it->second-- > 0)
          gone.push_back(&c);
      size_t rest = found.size() - fresh.size();
      if (fresh.empty() && gone.empty())
        return out + "\nnothing changed since this client's last check";
      out += "\nnew since this client's last check (" + std::to_string(fresh.size()) + ")" + (fresh.empty() ? "" : ":");
      out += grouped(shown, fresh, limit, "  ");
      out += "\ngone since (" + std::to_string(gone.size()) + ")" + (gone.empty() ? "" : ", where they were:");
      // (by file, in the order of their first)
      std::vector<std::string> files;
      std::map<std::string, std::string> lines;
      for (size_t k = 0; k < gone.size() && k < 50; ++k)
      {
        std::string& l = lines[gone[k]->path];
        if (l.empty())
          files.push_back(gone[k]->path);
        l += (l.empty() ? ": " : ", ") + std::to_string(gone[k]->line);
      }
      for (const std::string& f : files)
        out += "\n  " + f + lines[f];
      if (gone.size() > 50)
        out += "\n  ... " + std::to_string(gone.size() - 50) + " more";
      return out + "\nthe rest, as before: " + std::to_string(rest);
    }
    if (!flat)
    {
      std::vector<size_t> all;
      for (size_t k = 0; k < shown.size(); ++k)
        all.push_back(k);
      return out + grouped(shown, all, limit, "");
    }
    for (size_t k = 0; k < rows.size() && k < limit; ++k)
      out += "\n" + rows[k];
    if (rows.size() > limit)
      out += "\n... " + std::to_string(rows.size() - limit) + " more";
    return out;
  }
};
