// The driver: the C import: `extern "C" import` headers preprocessed by clang, their macros'
// constants, the library's functions left out; its declarations in CImport.hpp (Driver.hpp). A
// translation unit of its own since 2026-11-05 (main.cpp split, stage 2), moved without a change.
#include "Driver.hpp"

#include <optional>

namespace driver
{
std::string readWholeFile(const std::filesystem::path& path)
{
  std::string text;
  readFile(path, text);
  return text;
}

std::vector<std::string> makeDependencies(const std::string& text)
{
  std::vector<std::string> words;
  std::string word;
  auto end = [&]()
  {
    if (!word.empty())
      words.push_back(std::move(word));
    word.clear();
  };
  for (size_t i = 0; i < text.size(); ++i)
  {
    char c = text[i];
    if (c == '\\' && i + 1 < text.size() && (text[i + 1] == '\n' || text[i + 1] == '\r'))
    {
      while (i + 1 < text.size() && (text[i + 1] == '\n' || text[i + 1] == '\r'))
        ++i;
      end();
    }
    else if (c == '\\' && i + 1 < text.size() && (text[i + 1] == ' ' || text[i + 1] == '#'))
      word += text[++i];
    else if (c == '$' && i + 1 < text.size() && text[i + 1] == '$')
      word += text[++i];
    else if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
      end();
    else
      word += c;
  }
  end();
  size_t first = 0;
  while (first < words.size() && words[first].back() != ':')
    ++first;
  return first < words.size() ? std::vector<std::string>(words.begin() + first + 1, words.end()) : std::vector<std::string>{};
}

std::string fileStamp(const std::string& path)
{
  std::error_code ec;
  uintmax_t size = std::filesystem::file_size(path, ec);
  if (ec)
    return {};
  auto time = std::filesystem::last_write_time(path, ec);
  if (ec)
    return {};
  return std::to_string(size) + " " + std::to_string(int64_t(time.time_since_epoch().count())) + " " + path;
}

bool writeHeaderStamps(const std::string& makeDeps, const std::filesystem::path& source, const std::filesystem::path& out)
{
  std::vector<std::string> headers = makeDependencies(makeDeps);
  if (headers.empty())
    return false;
  std::string stamps;
  for (const std::string& h : headers)
  {
    if (std::filesystem::path(h).filename() == source.filename())
      continue; // the file of #includes clang was given, not a header (and deleted once done)
    std::string stamp = fileStamp(h);
    if (stamp.empty())
      return false;
    stamps += stamp + "\n";
  }
  FILE* f = fopen(out.string().c_str(), "wb");
  if (!f)
    return false;
  fwrite(stamps.data(), 1, stamps.size(), f);
  fclose(f);
  return true;
}

bool headersUnchanged(const std::filesystem::path& stampsPath)
{
  std::string stamps = readWholeFile(stampsPath);
  if (stamps.empty())
    return false;
  std::vector<std::string> lines;
  for (size_t pos = 0; pos < stamps.size();)
  {
    size_t end = stamps.find('\n', pos);
    if (end == std::string::npos)
      end = stamps.size();
    if (end > pos)
      lines.push_back(stamps.substr(pos, end - pos));
    pos = end + 1;
  }
  // (on every thread: the game's import reads hundreds of headers, a compile server's every build)
  std::atomic<bool> same{true};
  parallelFor(lines.size(), std::max(1u, std::thread::hardware_concurrency()), [&](size_t i)
  {
    const std::string& line = lines[i];
    size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
    if (same && (b == std::string::npos || fileStamp(line.substr(b + 1)) != line))
      same = false;
  });
  return same;
}

std::map<std::string, std::string> expandMacroCalls(const std::string& defines, const std::string& wrapper, const std::filesystem::path& source,
                                                    const std::string& clang, const std::string& includeArgs)
{
  std::vector<std::string> names;
  for (size_t p = 0; p < defines.size();)
  {
    size_t end = defines.find('\n', p);
    if (end == std::string::npos)
      end = defines.size();
    std::string line = defines.substr(p, end - p);
    p = end + 1;
    if (line.rfind("#define ", 0) != 0 || line.compare(8, 2, "__") == 0)
      continue;
    size_t nameEnd = line.find_first_of(" (", 8);
    if (nameEnd == std::string::npos || line[nameEnd] == '(')
      continue;
    bool call = false;
    for (size_t i = nameEnd + 1; i < line.size() && !call; ++i)
      if (line[i] == '(')
      {
        size_t j = i;
        while (j > nameEnd + 1 && line[j - 1] == ' ')
          --j;
        call = j > nameEnd + 1 && (isalnum((unsigned char)line[j - 1]) || line[j - 1] == '_');
      }
    // (a body that is a pragma is no constant, and expanded out of its place it is an error of clang's:
    // CoreFoundation's `#define CF_IMPLICIT_BRIDGING_DISABLED _Pragma("clang arc_cf_code_audited end")`, "not
    // currently inside '#pragma clang arc_cf_code_audited'", which failed every import of Apple's frameworks)
    if (call && line.find("_Pragma", nameEnd) == std::string::npos)
      names.push_back(line.substr(8, nameEnd - 8));
  }
  std::map<std::string, std::string> out;
  if (names.empty())
    return out;
  // Each one twice, the second time on other lines of another file: a body whose expansion is where it is used
  // (`__LINE__`, `__FILE__`, `__COUNTER__`: OpenCL's cl.h's `#define CL_PROGRAM_STRING_DEBUG_INFO "#line "
  // __CL_STRINGIFY(__LINE__) " \"" __FILE__ "\" \n\n"`) expands to two texts and stays as it is, no constant: in C its
  // value is the place of each use, not this file's line.
  std::string text = wrapper + "\n";
  for (size_t i = 0; i < names.size(); ++i)
    text += "__kpp_x_" + std::to_string(i) + "__ " + names[i] + "\n";
  text += "#line 1 \"kpp-import-elsewhere\"\n";
  for (size_t i = 0; i < names.size(); ++i)
    text += "__kpp_y_" + std::to_string(i) + "__ " + names[i] + "\n";
  std::filesystem::path expanded = source;
  expanded.replace_extension(".pp");
  FILE* w = fopen(source.string().c_str(), "wb");
  if (!w)
    return out;
  fwrite(text.data(), 1, text.size(), w);
  fclose(w);
  if (host::shell("\"" + clang + "\" -x c -w" + includeArgs + " \"" + source.string() + "\" -E -P -o \"" + expanded.string() + "\"") != 0)
    return out; // the bodies stay as they are (not constants)
  std::string result = readWholeFile(expanded);
  std::map<size_t, std::string> first, second;
  for (size_t p = 0; p < result.size();) // the markers' lines (one with an empty expansion is the marker alone)
  {
    size_t end = result.find('\n', p);
    if (end == std::string::npos)
      end = result.size();
    std::string line = result.substr(p, end - p);
    p = end + 1;
    bool again = line.rfind("__kpp_y_", 0) == 0;
    if (!again && line.rfind("__kpp_x_", 0) != 0)
      continue;
    size_t close = line.find("__ ", 8);
    if (close == std::string::npos)
      continue;
    size_t index = size_t(strtoull(line.c_str() + 8, nullptr, 10));
    std::string body = line.substr(close + 3);
    while (!body.empty() && (body.back() == ' ' || body.back() == '\r'))
      body.pop_back();
    (again ? second : first)[index] = body;
  }
  for (const auto& [index, body] : first)
    if (index < names.size() && !body.empty() && second.count(index) && second.at(index) == body)
      out[names[index]] = body;
  return out;
}

std::set<std::string> typedefNames(const std::string& text)
{
  std::set<std::string> names;
  auto identChar = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
  bool inTypedef = false;
  int depth = 0;
  char before = 0; // the last character before the identifier, spaces skipped
  for (size_t i = 0; i < text.size();)
  {
    char c = text[i];
    if (isdigit((unsigned char)c))
    {
      // a number, `0x10` and `1.5e3f` whole (its letters are no identifier)
      while (i < text.size() && (identChar(text[i]) || text[i] == '.'))
        ++i;
      before = '0';
      continue;
    }
    if (identChar(c))
    {
      size_t j = i;
      while (j < text.size() && identChar(text[j]))
        ++j;
      std::string_view word(text.data() + i, j - i);
      size_t next = j;
      while (next < text.size() && (text[next] == ' ' || text[next] == '\t' || text[next] == '\r' || text[next] == '\n'))
        ++next;
      char after = next < text.size() ? text[next] : 0;
      if (!inTypedef && word == "typedef" && (i == 0 || !identChar(text[i - 1])))
      {
        inTypedef = true;
        depth = 0;
      }
      else if (inTypedef && ((depth == 0 && (after == ',' || after == ';' || after == '[')) || (depth == 1 && before == '*' && after == ')')))
        names.insert(std::string(word));
      before = word.back();
      i = j;
      continue;
    }
    if (inTypedef)
    {
      if (c == '(' || c == '{' || c == '[')
        ++depth;
      else if ((c == ')' || c == '}' || c == ']') && depth > 0)
        --depth;
      else if (c == ';' && depth == 0)
        inTypedef = false;
    }
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
      before = c;
    ++i;
  }
  return names;
}

std::set<std::string> valueNames(const std::string& text, std::set<std::string>* functions, std::set<std::string>* variables)
{
  // The names the preprocessed headers declare as functions (an identifier followed by `(` outside
  // any brace, parenthesis or typedef, after a type: `extern int __res_ninit (res_state) ...;`) or
  // as enumerators (each item of an enum's braces: `_SC_PAGESIZE,`), which an object-like macro may
  // stand for (macroConstants). And in *variables those it declares as variables outside any brace or typedef: a name
  // after a type or a comma and before `;`, `,`, `=` or `[` (`extern int timezone, daylight;`; not a tag's, `struct
  // tm;`), or a pointer's in parentheses before a function's or an array's (libepoxy's `extern void
  // (*epoxy_glBindBuffer)(GLenum, GLuint);`).
  static const std::set<std::string> keywords = {"__attribute__", "__attribute", "__asm__", "__asm", "asm", "__declspec", "sizeof",
                                                 "typeof", "__typeof__", "__typeof", "_Alignas", "alignas", "_Alignof", "alignof",
                                                 "__alignof__", "__extension__", "_Static_assert", "static_assert", "__builtin_offsetof",
                                                 "_Generic", "__inline", "__inline__", "inline", "return", "if", "while", "for", "switch"};
  std::set<std::string> names;
  auto identChar = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
  int depth = 0, parens = 0;
  bool inTypedef = false;
  bool afterEnum = false, enumTag = false; // `enum` read (and its tag): its braces next, or no enum body
  std::vector<int> enumDepths; // the brace depths that are an enum's body
  bool itemStart = false;      // in an enum's body: the next identifier begins an item
  char before = 0;             // the last character before the current one, spaces skipped
  // the `)` that ends an attribute (`__attribute__((...))`, `__declspec(...)`): a name after it follows a type, as after the type
  // itself (clang's bmiintrin.h: `static __inline__ unsigned long long __attribute__((__always_inline__, __nodebug__))
  // __tzcnt_u64(...)`, which `#define _tzcnt_u64 __tzcnt_u64` names: until 2026-11-27 not a function, so no alias)
  size_t attributeClose = std::string::npos;
  std::string lastWord; // (the name before the current one: a tag's keyword, `struct tm;`)
  for (size_t i = 0; i < text.size();)
  {
    char c = text[i];
    if (c == '#' && (i == 0 || text[i - 1] == '\n'))
    {
      i = text.find('\n', i); // a #pragma line the preprocessor kept
      if (i == std::string::npos)
        break;
      continue;
    }
    if (c == '"' || c == '\'')
    {
      for (++i; i < text.size() && text[i] != c; ++i)
        if (text[i] == '\\')
          ++i;
      ++i;
      before = c;
      continue;
    }
    if (isdigit((unsigned char)c))
    {
      while (i < text.size() && (identChar(text[i]) || text[i] == '.'))
        ++i;
      before = '0';
      continue;
    }
    if (identChar(c))
    {
      size_t j = i;
      while (j < text.size() && identChar(text[j]))
        ++j;
      std::string word(text.data() + i, j - i);
      size_t next = j;
      while (next < text.size() && (text[next] == ' ' || text[next] == '\t' || text[next] == '\r' || text[next] == '\n'))
        ++next;
      char after = next < text.size() ? text[next] : 0;
      bool inEnum = !enumDepths.empty() && enumDepths.back() == depth && parens == 0;
      if (afterEnum && word != "enum")
      {
        afterEnum = !enumTag; // its tag; another name after it is no enum body (`enum E f(void) {`)
        enumTag = true;
      }
      if (word == "typedef" && depth == 0 && parens == 0)
        inTypedef = true;
      else if (word == "enum")
      {
        afterEnum = true;
        enumTag = false;
      }
      else if (inEnum && itemStart)
      {
        names.insert(word);
        itemStart = false;
      }
      else if (after == '(' && depth == 0 && parens == 0 && !inTypedef && !keywords.count(word) && (identChar(before) || before == '*'))
      {
        names.insert(word);
        if (functions)
          functions->insert(word);
      }
      else if (variables && depth == 0 && !inTypedef && !keywords.count(word))
      {
        // (a declarator after the first of its declaration's too, `extern int timezone, daylight;`: outside braces and
        // parentheses a comma separates declarators)
        bool plain = parens == 0 && (after == ';' || after == ',' || after == '=' || after == '[') &&
                     (identChar(before) || before == '*' || before == ',') && lastWord != "struct" && lastWord != "union" && lastWord != "enum";
        bool pointer = false;
        if (parens == 1 && before == '*' && after == ')')
        {
          size_t k = next + 1;
          while (k < text.size() && (text[k] == ' ' || text[k] == '\t' || text[k] == '\r' || text[k] == '\n'))
            ++k;
          pointer = k < text.size() && (text[k] == '(' || text[k] == '[');
        }
        if (plain || pointer)
          variables->insert(word);
      }
      if ((word == "__attribute__" || word == "__attribute" || word == "__declspec") && after == '(')
      {
        int open = 0;
        for (size_t k = next; k < text.size(); ++k)
          if (text[k] == '(')
            ++open;
          else if (text[k] == ')' && --open == 0)
          {
            attributeClose = k;
            break;
          }
      }
      before = word.back();
      lastWord = word;
      i = j;
      continue;
    }
    if (c == '{')
    {
      ++depth;
      if (afterEnum)
      {
        enumDepths.push_back(depth);
        itemStart = true;
      }
      afterEnum = false;
    }
    else if (c == '}')
    {
      if (!enumDepths.empty() && enumDepths.back() == depth)
        enumDepths.pop_back();
      depth = std::max(0, depth - 1);
      itemStart = false;
    }
    else if (c == '(')
      ++parens;
    else if (c == ')')
      parens = std::max(0, parens - 1);
    else if (c == ',' && !enumDepths.empty() && enumDepths.back() == depth && parens == 0)
      itemStart = true;
    else if (c == ';')
    {
      if (depth == 0)
        inTypedef = false;
    }
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
    {
      if (c != '{')
        afterEnum = false; // `enum E;`, `enum E* p`, `enum E f(`: no enum body
      before = i == attributeClose ? 'a' : c;
    }
    ++i;
  }
  return names;
}

std::set<std::string> tagNames(const std::string& text)
{
  std::set<std::string> names;
  auto identChar = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
  auto spaces = [&](size_t k)
  {
    while (k < text.size() && isspace((unsigned char)text[k]))
      ++k;
    return k;
  };
  for (std::string keyword : {"struct", "union"})
    for (size_t at = text.find(keyword); at != std::string::npos; at = text.find(keyword, at + keyword.size()))
    {
      if ((at > 0 && identChar(text[at - 1])) || (at + keyword.size() < text.size() && identChar(text[at + keyword.size()])))
        continue;
      size_t k = spaces(at + keyword.size());
      // (an attribute before the tag: `struct __attribute__((aligned(8))) name {`)
      while (text.compare(k, 13, "__attribute__") == 0 || text.compare(k, 10, "__declspec") == 0)
      {
        size_t close = text.find('(', k);
        for (int depth = 0; close < text.size(); ++close)
          if (text[close] == '(')
            ++depth;
          else if (text[close] == ')' && --depth == 0)
            break;
        if (close >= text.size())
          break;
        k = spaces(close + 1);
      }
      size_t end = k;
      while (end < text.size() && identChar(text[end]))
        ++end;
      if (end > k && !isdigit((unsigned char)text[k]) && spaces(end) < text.size() && text[spaces(end)] == '{')
        names.insert(text.substr(k, end - k));
    }
  return names;
}

std::string renameNamesBeforeTheirMacros(std::string& text, const std::string& defines, const std::string& symbolPrefix,
                                         std::set<std::string>& renamedFunctions)
{
  // A macro of another name, `#define NAME OTHER`, where the headers declared NAME before it as what
  // OTHER is, a type or a function: tlhelp32.h's ANSI PROCESSENTRY32 and Process32First, then, under
  // UNICODE, `#define PROCESSENTRY32 PROCESSENTRY32W` and `#define Process32First Process32FirstW`;
  // glibc's string.h's basename and libgen.h's `#define basename __xpg_basename`. C code after the
  // headers reads NAME as OTHER, and the declarations before the macro keep NAME, which such code
  // cannot write. The import does the same: each NAME of the preprocessed text (every one is before
  // the macro: the preprocessor wrote OTHER for those after it) becomes NAME__before_its_macro, a
  // function's declaration keeping its symbol through an asm label (the symbol itself: macOS's has
  // symbolPrefix, `_`, before the name), and NAME is OTHER, a typedef of its type (returned) or
  // macroConstants' constant of its function (renamedFunctions: one of an internal name too, MinGW-w64's
  // `#define __setusermatherr __mingw_setusermatherr`). Until 2026-11-30 the import kept
  // NAME's own declaration and dropped the macro: a program's PROCESSENTRY32 was the ANSI struct and
  // its Process32First the ANSI function, which it called with no error. A macro of an enumerator
  // (glibc's `#define MSG_TRYHARD MSG_DONTROUTE`, of its value) leaves it as it is.
  auto identifier = [](const std::string& s)
  {
    if (s.empty() || !(isalpha((unsigned char)s[0]) || s[0] == '_'))
      return false;
    for (char ch : s)
      if (!(isalnum((unsigned char)ch) || ch == '_'))
        return false;
    return true;
  };
  std::map<std::string, std::string> macros;
  for (size_t p = 0; p < defines.size();)
  {
    size_t end = defines.find('\n', p);
    if (end == std::string::npos)
      end = defines.size();
    std::string line = defines.substr(p, end - p);
    p = end + 1;
    if (line.rfind("#define ", 0) != 0)
      continue;
    size_t nameEnd = line.find_first_of(" (", 8);
    if (nameEnd == std::string::npos || line[nameEnd] == '(')
      continue;
    std::string name = line.substr(8, nameEnd - 8), body = line.substr(nameEnd + 1);
    while (!body.empty() && (body.back() == ' ' || body.back() == '\r'))
      body.pop_back();
    if (identifier(body) && body != name)
      macros[name] = body;
  }
  if (macros.empty())
    return std::string();
  std::set<std::string> types = typedefNames(text), functions;
  valueNames(text, &functions);
  std::map<std::string, bool> renamed; // each NAME renamed, true for a function's, false for a type's
  for (const auto& [name, body] : macros)
    if (types.count(name) && types.count(body))
      renamed[name] = false;
    else if (functions.count(name) && functions.count(body) && !types.count(name))
      renamed[name] = true;
  if (renamed.empty())
    return std::string();
  struct Edit
  {
    size_t at = 0, length = 0;
    std::string text;
  };
  std::vector<Edit> edits;
  auto identChar = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
  int depth = 0, parens = 0;
  char before = 0;                              // the last character before the current one, spaces skipped
  size_t attributeClose = std::string::npos;    // the `)` that ends an attribute: a name after it follows a type (valueNames)
  for (size_t i = 0; i < text.size();)
  {
    char c = text[i];
    if (c == '#' && (i == 0 || text[i - 1] == '\n'))
    {
      i = text.find('\n', i); // a #pragma line the preprocessor kept
      if (i == std::string::npos)
        break;
      continue;
    }
    if (c == '"' || c == '\'')
    {
      for (++i; i < text.size() && text[i] != c; ++i)
        if (text[i] == '\\')
          ++i;
      ++i;
      before = c;
      continue;
    }
    if (isdigit((unsigned char)c))
    {
      while (i < text.size() && (identChar(text[i]) || text[i] == '.'))
        ++i;
      before = '0';
      continue;
    }
    if (identChar(c))
    {
      size_t j = i;
      while (j < text.size() && identChar(text[j]))
        ++j;
      std::string word(text.data() + i, j - i);
      size_t next = j;
      while (next < text.size() && (text[next] == ' ' || text[next] == '\t' || text[next] == '\r' || text[next] == '\n'))
        ++next;
      if (auto r = renamed.find(word); r != renamed.end())
      {
        edits.push_back({i, j - i, word + "__before_its_macro"});
        // A declaration of the function, as valueNames finds one, ended by a `;` after its
        // parameters and without an asm label of its own (not a definition, `{`): it links as the
        // name it was written with. (A plain `asm("...")` of the header's, after this one, wins.)
        if (r->second && next < text.size() && text[next] == '(' && depth == 0 && parens == 0 && (identChar(before) || before == '*'))
        {
          int open = 0;
          size_t close = std::string::npos;
          for (size_t k = next; k < text.size(); ++k)
            if (text[k] == '(')
              ++open;
            else if (text[k] == ')' && --open == 0)
            {
              close = k;
              break;
            }
          size_t end = close == std::string::npos ? close : text.find_first_of(";{", close);
          if (end != std::string::npos && text[end] == ';' && text.find("__asm", close) > end)
            edits.push_back({close + 1, 0, " __asm__(\"" + symbolPrefix + word + "\")"});
        }
      }
      if ((word == "__attribute__" || word == "__attribute" || word == "__declspec") && next < text.size() && text[next] == '(')
      {
        int open = 0;
        for (size_t k = next; k < text.size(); ++k)
          if (text[k] == '(')
            ++open;
          else if (text[k] == ')' && --open == 0)
          {
            attributeClose = k;
            break;
          }
      }
      before = word.back();
      i = j;
      continue;
    }
    if (c == '{')
      ++depth;
    else if (c == '}')
      depth = std::max(0, depth - 1);
    else if (c == '(')
      ++parens;
    else if (c == ')')
      parens = std::max(0, parens - 1);
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
      before = i == attributeClose ? 'a' : c;
    ++i;
  }
  // (a label after its parameters comes after the renames among them)
  std::stable_sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.at < b.at; });
  std::string out;
  out.reserve(text.size() + edits.size() * 24);
  size_t copied = 0;
  for (const Edit& e : edits)
  {
    out.append(text, copied, e.at - copied);
    out += e.text;
    copied = e.at + e.length;
  }
  out.append(text, copied, std::string::npos);
  text = std::move(out);
  std::string typedefs;
  for (const auto& [name, function] : renamed)
    if (!function)
      typedefs += "typedef " + macros[name] + " " + name + ";\n";
    else
      renamedFunctions.insert(name);
  return typedefs;
}

// An integer type of C as macroConstants writes one (int, unsigned int, long long, unsigned long long): its width and
// whether it is unsigned. A long is the one of its width on the target, an int where the target's long has 32 bits
// (Windows), a long long where 64.
struct CIntegerKind
{
  int bits = 32;
  bool isUnsigned = false;
};

static std::string cIntegerTypeName(CIntegerKind kind)
{
  return kind.bits == 64 ? (kind.isUnsigned ? "unsigned long long" : "long long") : (kind.isUnsigned ? "unsigned int" : "int");
}

// C's type of an integer literal (C11 6.4.4.1): the first of its list that holds its value, a decimal literal's int, long
// and long long, a hexadecimal or octal one's int, unsigned int, long, unsigned long, long long and unsigned long long, its
// suffix starting the list later (u the unsigned ones, l from long, ll from long long); one no type holds an unsigned long
// long, as clang and GCC make it. MSVC's suffixes say their type: i64 a long long, i32 an int, ui64 and ui32 their unsigned
// ones. None for text that is no integer literal.
static std::optional<CIntegerKind> cIntegerLiteralKind(const std::string& literal, int longBits)
{
  if (literal.empty() || !isdigit((unsigned char)literal[0]))
    return std::nullopt;
  int base = 10;
  size_t i = 0;
  if (literal.size() > 2 && literal[0] == '0' && (literal[1] == 'x' || literal[1] == 'X'))
    base = 16, i = 2;
  else if (literal[0] == '0')
    base = 8;
  unsigned long long value = 0;
  bool tooBig = false;
  for (; i < literal.size() && isxdigit((unsigned char)literal[i]); ++i)
  {
    int digit = isdigit((unsigned char)literal[i]) ? literal[i] - '0' : tolower((unsigned char)literal[i]) - 'a' + 10;
    if (digit >= base)
      return std::nullopt;
    if (value > (~0ull - digit) / base)
      tooBig = true;
    value = value * base + digit;
  }
  std::string suffix;
  for (; i < literal.size(); ++i)
    suffix += (char)tolower((unsigned char)literal[i]);
  bool isUnsigned = suffix.find('u') != std::string::npos;
  std::string size = suffix;
  size.erase(std::remove(size.begin(), size.end(), 'u'), size.end());
  if (size == "i64" || size == "i32")
    return CIntegerKind{size == "i64" ? 64 : 32, isUnsigned};
  if (size != "" && size != "l" && size != "ll")
    return std::nullopt;
  const CIntegerKind kinds[] = {{32, false}, {32, true}, {longBits, false}, {longBits, true}, {64, false}, {64, true}};
  for (size_t k = size == "ll" ? 4 : size == "l" ? 2 : 0; k < 6 && !tooBig; ++k)
  {
    const CIntegerKind& kind = kinds[k];
    if (kind.isUnsigned != isUnsigned && (isUnsigned || base == 10))
      continue;
    if (value <= (kind.isUnsigned ? (kind.bits == 64 ? ~0ull : (1ull << kind.bits) - 1) : (1ull << (kind.bits - 1)) - 1))
      return kind;
  }
  return CIntegerKind{64, true};
}

// C's type of an integer constant of a type macroConstants wrote or a cast named (integerTypes), promoted: a char or a short
// an int. None for a type it does not know the width of (a typedef's name: uint32_t).
static std::optional<CIntegerKind> cIntegerKindOf(const std::string& type, int longBits)
{
  static const std::map<std::string, CIntegerKind> fixed = {
    {"int", {32, false}}, {"signed", {32, false}}, {"signed int", {32, false}}, {"unsigned", {32, true}}, {"unsigned int", {32, true}},
    {"long long", {64, false}}, {"long long int", {64, false}}, {"unsigned long long", {64, true}},
    {"unsigned long long int", {64, true}}, {"char", {32, false}}, {"signed char", {32, false}}, {"unsigned char", {32, false}},
    {"short", {32, false}}, {"unsigned short", {32, false}}};
  if (auto f = fixed.find(type); f != fixed.end())
    return f->second;
  if (type == "long" || type == "long int" || type == "signed long")
    return CIntegerKind{longBits, false};
  if (type == "unsigned long" || type == "unsigned long int")
    return CIntegerKind{longBits, true};
  return std::nullopt;
}

// C's usual arithmetic conversions of two promoted integer operands: the wider one's type, an unsigned one of the same width
// where either is unsigned (a long long holds every unsigned int).
static CIntegerKind commonKind(CIntegerKind a, CIntegerKind b)
{
  if (a.bits != b.bits)
    return a.bits > b.bits ? a : b;
  return CIntegerKind{a.bits, a.isUnsigned || b.isUnsigned};
}

std::string macroConstants(const std::string& defines, const std::map<std::string, std::string>& expansions, const std::set<std::string>& typedefs,
                           const std::set<std::string>& values, const std::set<std::string>& tags, const std::set<std::string>& renamedFunctions,
                           const std::set<std::string>& variables)
{
  std::string out = "\n// Object-like macros, as constants.\n";
  // Names of object-like macros with a body: a body may refer to them (INFINITY uses _HUGE_ENUF).
  std::set<std::string> candidates;
  std::map<std::string, std::string> bodies; // each one's body, internal ones' too (glibc's __PRI64_PREFIX)
  {
    size_t p = 0;
    while (p < defines.size())
    {
      size_t end = defines.find('\n', p);
      if (end == std::string::npos)
        end = defines.size();
      std::string line = defines.substr(p, end - p);
      p = end + 1;
      if (line.rfind("#define ", 0) != 0)
        continue;
      size_t nameEnd = line.find_first_of(" (", 8);
      if (nameEnd == std::string::npos || line[nameEnd] == '(' || nameEnd + 1 >= line.size())
        continue;
      candidates.insert(line.substr(8, nameEnd - 8));
      std::string body = line.substr(nameEnd + 1);
      while (!body.empty() && (body.back() == ' ' || body.back() == '\r'))
        body.pop_back();
      bodies[line.substr(8, nameEnd - 8)] = body;
    }
  }
  static const std::set<std::string> typeWords = {"float", "double", "int", "long", "short", "char", "unsigned", "signed", "const",
                                                  "sizeof", "size_t", "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t",
                                                  "uint32_t", "uint64_t", "intptr_t", "uintptr_t", "wchar_t", "bool", "true", "false",
                                                  "DWORD", "WORD", "BYTE", "HANDLE", "LONG", "ULONG", "UINT", "INT", "LONG_PTR", "ULONG_PTR",
                                                  "LPVOID", "SIZE_T", "DWORD_PTR", "HRESULT", "BOOL", "LONGLONG", "ULONGLONG", "UINT_PTR", "INT_PTR",
                                                  "clock_t", "time_t", "ptrdiff_t", "errno_t", "wint_t", "intmax_t", "uintmax_t", "UINT8", "UINT16",
                                                  "UINT32", "UINT64", "INT8", "INT16", "INT32", "INT64", "ULONG64", "LONG64", "DWORD64", "USHORT",
                                                  "SHORT", "UCHAR", "CHAR", "WCHAR"};
  std::map<std::string, std::string> integerTypes; // constants with a plain integer body, by name
  // (the target's long: 32 bits on Windows, 64 on the others, as its literals' types say)
  int longBits = bodies.count("__SIZEOF_LONG__") && bodies["__SIZEOF_LONG__"] == "4" ? 32 : 64;
  std::map<std::string, std::string> floatTypes;   // constants with a plain floating literal body (__FLT_MAX__), by name
  std::vector<std::pair<std::string, std::string>> laterAliases; // (name, the macro it names) not typed when read
  std::vector<std::pair<std::string, std::string>> bracedInitializers; // (name, its body in braces), typed after the others
  std::set<std::string> constants; // every macro made a constant, of a type it shows (`((DWORD )0xC0000005L)`) or not, by name
  std::set<std::string> valueAliases; // constants that alias a declared function or enumerator (values)
  auto identifier = [](const std::string& s)
  {
    if (s.empty() || !(isalpha((unsigned char)s[0]) || s[0] == '_'))
      return false;
    for (char ch : s)
      if (!(isalnum((unsigned char)ch) || ch == '_'))
        return false;
    return true;
  };
  // `3.40282347e+38F`, `2.2204460492503131e-16`: a decimal floating literal.
  auto floatLiteral = [](const std::string& body)
  {
    return !body.empty() && isdigit((unsigned char)body[0]) && body.find_first_not_of("0123456789.eE+-fFlL") == std::string::npos &&
           body.find_first_of(".eE") != std::string::npos;
  };
  // A floating literal among a body's numbers (`* 0.5`, `2e3 + 1`): a '.' or a decimal exponent in a
  // number, never an E of a name. `(WSABASEERR + 13)`, MinGW-w64's WSAEACCES, is an int (taken for a
  // double, `DERIVED / 2` divided as one).
  auto floatingNumber = [](const std::string& body)
  {
    for (size_t i = 0; i < body.size(); ++i)
    {
      bool inName = i > 0 && (isalnum((unsigned char)body[i - 1]) || body[i - 1] == '_');
      bool starts = isdigit((unsigned char)body[i]) || (body[i] == '.' && i + 1 < body.size() && isdigit((unsigned char)body[i + 1]));
      if (inName || !starts)
        continue;
      bool hex = body[i] == '0' && i + 1 < body.size() && (body[i + 1] == 'x' || body[i + 1] == 'X');
      size_t j = i;
      bool floating = false;
      while (j < body.size() && (isalnum((unsigned char)body[j]) || body[j] == '.' || body[j] == '_' ||
                                 (!hex && (body[j] == '+' || body[j] == '-') && (body[j - 1] == 'e' || body[j - 1] == 'E'))))
      {
        floating = floating || (!hex && (body[j] == '.' || body[j] == 'e' || body[j] == 'E'));
        ++j;
      }
      if (floating)
        return true;
      i = j - 1;
    }
    return false;
  };
  // The body without the parentheses around all of it, and its blanks at either end.
  auto unwrapped = [](std::string s)
  {
    for (;;)
    {
      size_t first = s.find_first_not_of(' '), last = s.find_last_not_of(' ');
      if (first == std::string::npos)
        return std::string();
      s = s.substr(first, last - first + 1);
      if (s.front() != '(' || s.back() != ')')
        return s;
      int depth = 0;
      size_t close = 0;
      for (char quote = 0; close < s.size(); ++close)
      {
        char c = s[close];
        if (quote)
        {
          if (c == '\\')
            ++close;
          else if (c == quote)
            quote = 0;
        }
        else if (c == '"' || c == '\'')
          quote = c;
        else if (c == '(')
          ++depth;
        else if (c == ')' && --depth == 0)
          break;
      }
      if (close != s.size() - 1)
        return s; // (`(a) + (b)`)
      s = s.substr(1, s.size() - 2);
    }
  };
  // A body that is C's null pointer constant written as a pointer, the literal 0 cast to void* (C's 6.3.2.3 3), which every
  // pointer type takes as it takes NULL: stddef.h's own body of NULL, `((void *)0)`, and vulkan_core.h's `#define
  // VK_NULL_HANDLE ((void*)0)`, a value of each of its handles' types.
  auto nullPointer = [&](const std::string& body)
  {
    std::string s = unwrapped(body);
    s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
    return s.rfind("(void*)", 0) == 0 && isZeroLiteral(unwrapped(s.substr(7)));
  };
  // A body that is one string literal, `"text"` or `L"text"`, in parentheses or not; not one that has one inside, as
  // wininet.h's `#define INTERNET_MAX_URL_LENGTH (INTERNET_MAX_SCHEME_LENGTH + sizeof("://") + INTERNET_MAX_PATH_LENGTH)`, a
  // number (until 2026-11-30 a `const char*` of the number's value, which printing crashed on).
  auto stringLiteral = [&](const std::string& body)
  {
    std::string s = unwrapped(body);
    if (s.rfind("L\"", 0) == 0)
      s.erase(0, 1);
    return s.size() >= 2 && s.front() == '"' && s.find('"', 1) == s.size() - 1;
  };
  // A body of string literals beside each other, or beside names of macros of them (glibc's `#define PRId64
  // __PRI64_PREFIX "d"`, under `# define __PRI64_PREFIX "l"`), which C reads as one literal: the literals beside each
  // other, which kpp reads as one too (`"l" "d"`), or "" when the body is no such thing (or mixes `L"` with `"`).
  std::function<std::string(const std::string&, int)> concatenation = [&](const std::string& body, int depth) -> std::string
  {
    std::string out;
    size_t pieces = 0;
    bool wide = false;
    for (size_t i = 0; i < body.size() && depth < 8;)
    {
      std::string piece;
      if (body[i] == ' ')
      {
        ++i;
        continue;
      }
      if (body[i] == '"' || body.compare(i, 2, "L\"") == 0)
      {
        size_t start = i;
        for (i += body[i] == 'L' ? 2 : 1; i < body.size() && body[i] != '"'; ++i)
          i += body[i] == '\\';
        if (i >= body.size())
          return "";
        piece = body.substr(start, ++i - start);
      }
      else if (isalpha((unsigned char)body[i]) || body[i] == '_')
      {
        size_t start = i;
        while (i < body.size() && (isalnum((unsigned char)body[i]) || body[i] == '_'))
          ++i;
        auto named = bodies.find(body.substr(start, i - start));
        piece = named == bodies.end() ? "" : stringLiteral(named->second) ? unwrapped(named->second) : concatenation(named->second, depth + 1);
        if (piece.empty())
          return "";
      }
      else
        return "";
      if (pieces++ && (piece[0] == 'L') != wide)
        return "";
      wide = piece[0] == 'L';
      out += (out.empty() ? "" : " ") + piece;
    }
    return pieces >= 2 ? out : "";
  };
  // A body with a string literal beside a name (`NAME "d"`, `"d" NAME`), which C reads as two literals made one and
  // kpp's C as no expression, not a sizeof's operand (`sizeof("://")`) or a cast's (`((LPCWSTR)L"text")`).
  auto literalBesideName = [](const std::string& body)
  {
    auto nameCharacter = [](char c) { return isalnum((unsigned char)c) || c == '_' || c == '"'; };
    for (size_t i = 0; i < body.size(); ++i)
    {
      if (body[i] != '"')
        continue;
      size_t start = i > 0 && body[i - 1] == 'L' ? i - 1 : i; // (its L is the literal's)
      size_t before = start == 0 ? std::string::npos : body.find_last_not_of(' ', start - 1);
      size_t close = i + 1;
      while (close < body.size() && body[close] != '"')
        close += body[close] == '\\' ? 2 : 1;
      size_t after = close < body.size() ? body.find_first_not_of(' ', close + 1) : std::string::npos;
      if ((before != std::string::npos && nameCharacter(body[before])) || (after != std::string::npos && nameCharacter(body[after])))
        return true;
      i = close;
    }
    return false;
  };
  // A body whose value a comparison or a logical operator makes (`==`, `!=`, `<`, `>`, `<=`, `>=`, `&&`, `||` outside
  // parentheses, or a `!` of all of it): C's int, which kpp's operators make a bool.
  auto truthValue = [&](const std::string& body)
  {
    std::string s = unwrapped(body);
    int lowest = 0; // the lowest precedence of a binary operator outside parentheses, C's: ?: 1, || 2, && 3, ... * / % 11
    int depth = 0;
    bool operand = false; // whether an operand ends just before, so that an operator after it is a binary one
    for (size_t i = 0; i < s.size(); ++i)
    {
      char c = s[i];
      if (c == '"' || c == '\'')
      {
        for (++i; i < s.size() && s[i] != c; ++i)
          i += s[i] == '\\';
        operand = true;
        continue;
      }
      if (isalnum((unsigned char)c) || c == '_' || c == '.' || c == ')')
      {
        depth -= c == ')';
        operand = true;
        continue;
      }
      if (c == ' ')
        continue;
      if (c == '(' || depth > 0)
      {
        depth += c == '(';
        operand = false;
        continue;
      }
      // C's precedence: ?: 1, || 2, && 3, | 4, ^ 5, & 6, == != 7, < > <= >= 8, << >> 9, + - 10, * / % 11
      std::string two = s.substr(i, 2);
      if (two == "->")
      {
        ++i; // (a member's, `p->m`: no operator)
        continue;
      }
      int level = 0;
      if (two == "||" || two == "&&" || two == "==" || two == "!=" || two == "<=" || two == ">=" || two == "<<" || two == ">>")
      {
        level = two == "||" ? 2 : two == "&&" ? 3 : two == "==" || two == "!=" ? 7 : two[0] == two[1] ? 9 : 8;
        ++i;
      }
      else if (c == '?' || c == ':')
        level = 1;
      else if (c == '<' || c == '>')
        level = 8;
      else if (operand && (c == '*' || c == '/' || c == '%')) // (a binary operator, after an operand: not `*p`, `-x`, `&x`)
        level = 11;
      else if (operand)
        level = c == '|' ? 4 : c == '^' ? 5 : c == '&' ? 6 : c == '+' || c == '-' ? 10 : 0;
      if (level && (!lowest || level < lowest))
        lowest = level;
      operand = false;
    }
    return lowest == 2 || lowest == 3 || lowest == 7 || lowest == 8 || (!lowest && !s.empty() && s.front() == '!');
  };
  // The operands that give a body its value: a comma expression's last one, a choice's second and third (`c ? a : b`,
  // whose condition's type is not the value's), the body itself otherwise.
  std::function<void(const std::string&, std::vector<std::string>&)> valueOperands = [&](const std::string& body,
                                                                                        std::vector<std::string>& operands)
  {
    std::string s = unwrapped(body);
    size_t comma = std::string::npos, question = std::string::npos, colon = std::string::npos;
    int depth = 0, inner = 0; // inner: the choices inside the first one's second operand, not closed yet
    for (size_t i = 0; i < s.size(); ++i)
    {
      char c = s[i];
      if (c == '"' || c == '\'')
      {
        for (++i; i < s.size() && s[i] != c; ++i)
          i += s[i] == '\\';
        continue;
      }
      depth += c == '(' ? 1 : c == ')' ? -1 : 0;
      if (depth != 0)
        continue;
      if (c == ',')
        comma = i;
      else if (c == '?' && question == std::string::npos)
        question = i;
      else if (c == '?' && colon == std::string::npos)
        ++inner;
      else if (c == ':' && question != std::string::npos && colon == std::string::npos && inner-- == 0)
        colon = i;
    }
    if (comma != std::string::npos)
      valueOperands(s.substr(comma + 1), operands);
    else if (question != std::string::npos && colon != std::string::npos)
    {
      valueOperands(s.substr(question + 1, colon - question - 1), operands);
      valueOperands(s.substr(colon + 1), operands);
    }
    else
      operands.push_back(s);
  };
  // A body that is a list, values with commas between them outside parentheses, which C code writes in braces
  // (d3d9types.h's `#define D3DSINCOSCONST1 -1.5500992e-006f, -2.1701389e-005f, 0.0026041667f, 0.00026041668f`, for
  // `float c[4] = {D3DSINCOSCONST1};`): no expression, so no constant (its declaration was a parse error, ignored).
  auto listOfValues = [](const std::string& body)
  {
    int depth = 0;
    for (size_t i = 0; i < body.size(); ++i)
    {
      char c = body[i];
      if (c == '"' || c == '\'')
      {
        for (++i; i < body.size() && body[i] != c; ++i)
          i += body[i] == '\\';
        continue;
      }
      depth += c == '(' ? 1 : c == ')' ? -1 : 0;
      if (depth == 0 && c == ',')
        return true;
    }
    return false;
  };
  for (size_t p = 0; p < defines.size();)
  {
    size_t end = defines.find('\n', p);
    if (end == std::string::npos)
      end = defines.size();
    std::string line = defines.substr(p, end - p);
    p = end + 1;
    if (line.rfind("#define ", 0) != 0)
      continue;
    size_t nameEnd = line.find_first_of(" (", 8);
    if (nameEnd == std::string::npos || line[nameEnd] == '(' || nameEnd + 1 >= line.size())
      continue;
    std::string body = line.substr(nameEnd + 1);
    while (!body.empty() && (body.back() == ' ' || body.back() == '\r'))
      body.pop_back();
    if (auto e = expansions.find(line.substr(8, nameEnd - 8)); e != expansions.end())
      body = e->second;
    if (floatLiteral(body))
    {
      floatTypes[line.substr(8, nameEnd - 8)] = body.back() == 'f' || body.back() == 'F' ? "float" : "double";
      continue;
    }
    // A negative one in parentheses is plain too (corecrt_math.h's `_FINITE (-1)`, which FP_NORMAL names).
    if (body.size() > 3 && body.front() == '(' && body.back() == ')' && body[1] == '-')
      body = body.substr(2, body.size() - 3);
    // (C's type of the literal: cIntegerLiteralKind)
    if (std::optional<CIntegerKind> kind = cIntegerLiteralKind(body, longBits))
      integerTypes[line.substr(8, nameEnd - 8)] = cIntegerTypeName(*kind);
  }
  size_t pos = 0;
  while (pos < defines.size())
  {
    size_t end = defines.find('\n', pos);
    if (end == std::string::npos)
      end = defines.size();
    std::string line = defines.substr(pos, end - pos);
    pos = end + 1;
    if (line.rfind("#define ", 0) != 0)
      continue;
    size_t nameStart = 8;
    size_t nameEnd = line.find_first_of(" (", nameStart);
    if (nameEnd == std::string::npos || line[nameEnd] == '(')
      continue; // function-like or empty
    std::string name = line.substr(nameStart, nameEnd - nameStart);
    std::string body = line.substr(nameEnd + 1);
    while (!body.empty() && (body.back() == ' ' || body.back() == '\r'))
      body.pop_back();
    if (auto e = expansions.find(name); e != expansions.end())
      body = e->second;
    // __FILE__-style internals stay out, unless a plain number (__LONG_LONG_MAX__, __FLT_MAX__), the function a declaration
    // of the name was renamed for (renameNamesBeforeTheirMacros) or another macro's name (glibc's bits/endian.h `#define
    // __BYTE_ORDER __LITTLE_ENDIAN`, which endian.h's BYTE_ORDER names, and SDL_endian.h's SDL_BYTEORDER: until 2026-12-01
    // none was a constant, "'__BYTE_ORDER' is not declared" in SDL3's X11 code), which is one where the macro it names is
    bool internal = name.rfind("__", 0) == 0 && !renamedFunctions.count(name);
    bool alias = identifier(body) && body != name && candidates.count(body);
    // (a negative one in parentheses too, as integerTypes reads it: clang's `#define __DBL_MIN_10_EXP__ (-307)`, which
    // float.h's DBL_MIN_10_EXP names; until 2026-12-02 none, "an unresolved name (__DBL_MIN_10_EXP__)" in libpng's
    // png_pow10)
    std::string number =
      body.size() > 3 && body.front() == '(' && body.back() == ')' && body[1] == '-' ? body.substr(2, body.size() - 3) : body;
    bool plainNumber = number.find_first_not_of("0123456789xXabcdefABCDEFuUlL") == std::string::npos || floatLiteral(number);
    // (not NULL, stddef.h's `((void *)0)` too: kpp writes nullptr, and a program that names NULL is an error; until
    // 2026-12-02 an import of libpng's png.h had it, and SDL_thread.h's two macros of it: voidPointerCast's comment)
    if (name.empty() || body.empty() || (internal && !alias && !plainNumber) || name == "NULL")
      continue;
    // A macro of NULL (winhttp.h's `#define WINHTTP_NO_REFERER NULL`, which its functions take for a pointer parameter not
    // given): kpp's null pointer, as the converter writes NULL, which converts to every pointer type; a macro of it is an
    // alias (laterAliases). Until 2026-12-05 none was a constant, "'WINHTTP_NO_REFERER' is not declared", 8 of them in
    // OpenTTD's http_winhttp.cpp. So is one of what NULL is (nullPointer), until 2026-12-22 a void*, which no other pointer
    // type takes in kpp.
    if (body == "NULL" || nullPointer(body))
    {
      out += "const auto " + name + " = nullptr;\n";
      constants.insert(name);
      continue;
    }
    // (until 2026-11-30 a `const char*` that kpp's C read without its value, PRId64 printed as "")
    if (std::string literals = concatenation(body, 0); !literals.empty())
    {
      out += std::string("const ") + (literals[0] == 'L' ? "wchar_t*" : "char*") + " " + name + " = " + literals + ";\n";
      constants.insert(name);
      continue;
    }
    // (a list in braces, a type's static initializer: a constant of that type, after the others' (bracedInitializers))
    if (body.size() >= 2 && body.front() == '{' && body.back() == '}')
    {
      bracedInitializers.emplace_back(name, body);
      continue;
    }
    bool hasNumber = false, ok = true, call = false, namesKnown = true;
    bool tagNext = false; // `struct` or `union` read in a sizeof's parentheses: its tag is the next name
    int depth = 0, sizeofDepth = -1; // the parentheses open, and their number outside the sizeof's that the text is in
    int quotes = 0;
    std::string stringPrefix; // L before the body's string literal
    // (whether a sizeof ends where the text before `at` does, spaces skipped)
    auto sizeofBefore = [&](size_t at)
    {
      while (at > 0 && body[at - 1] == ' ')
        --at;
      return at >= 6 && body.compare(at - 6, 6, "sizeof") == 0 &&
             (at == 6 || !(isalnum((unsigned char)body[at - 7]) || body[at - 7] == '_'));
    };
    for (size_t i = 0; i < body.size(); ++i)
    {
      char c = body[i];
      bool prevIdent = i > 0 && (isalnum((unsigned char)body[i - 1]) || body[i - 1] == '_');
      if (c == '\'' && quotes % 2 == 0)
      {
        // A character literal is a number, C's int, and its letters are no names: winsock2.h's `#define FIONREAD
        // _IOR('f',127,u_long)`, expanded `(0x40000000|(((long)sizeof(u_long)&0x7f)<<16)|(('f')<<8)|(127))`, and
        // dbus-protocol.h's `#define DBUS_TYPE_STRING ((int) 's')`. Until 2026-12-01 and 2026-12-02 the letter was read as a
        // name no header declares, so none of these was a constant: "'FIONREAD' is not declared" (Unreal's Sockets,
        // SocketsBSD.cpp's ioctlsocket).
        size_t close = i + 1;
        while (close < body.size() && body[close] != '\'')
          close += body[close] == '\\' ? 2 : 1;
        if (close >= body.size())
        {
          ok = false;
          break;
        }
        hasNumber = true;
        i = close;
        continue;
      }
      if (c == '"')
        ++quotes;
      else if (isdigit((unsigned char)c))
        hasNumber = hasNumber || !prevIdent; // a digit inside a name (_SAL1_1_) is not a number
      else if (c == '=')
      {
        // A comparison's (`!=`, `==`, `<=`, `>=`), never an assignment's (`=`, `|=`, `<<=`): winbase.h's
        // `#define PROC_THREAD_ATTRIBUTE_HANDLE_LIST ProcThreadAttributeValue (ProcThreadAttributeHandleList, FALSE, TRUE,
        // FALSE)`, whose ProcThreadAttributeValue chooses by `(Thread != FALSE) ? ... : 0`, until 2026-11-30 no
        // constant, "'PROC_THREAD_ATTRIBUTE_HANDLE_LIST' is not declared" (Unreal's CreateProc).
        char before = i > 0 ? body[i - 1] : ' ', after = i + 1 < body.size() ? body[i + 1] : ' ';
        bool shift = (before == '<' || before == '>') && i > 1 && body[i - 2] == before;
        if (shift || !(before == '!' || before == '<' || before == '>' || before == '=' || after == '='))
          ok = false;
      }
      // (an array type's brackets in a sizeof: linux/joystick.h's `#define JSIOCGAXMAP _IOR('j', 0x32, __u8[ABS_CNT])`)
      else if (!(isalnum((unsigned char)c) || strchr("_ .+-*/%()<>|&~!^,'?:\\xX", c)) &&
               !((c == '[' || c == ']') && sizeofDepth >= 0))
        ok = false;
      if ((isalpha((unsigned char)c) || c == '_') && !prevIdent && quotes % 2 == 0)
      {
        // An identifier: it must be a type word, a typedef of the headers, another constant macro or a
        // declared enumerator for the body to be a constant (combaseapi.h's `#define CLSCTX_ALL
        // (CLSCTX_INPROC_SERVER| ... | CLSCTX_REMOTE_SERVER)`, of CLSCTX's enumerators: until 2026-11-22 none,
        // "'CLSCTX_ALL' is not declared" for Unreal's CoCreateInstance of its network list manager).
        size_t j = i;
        while (j < body.size() && (isalnum((unsigned char)body[j]) || body[j] == '_'))
          ++j;
        std::string word = body.substr(i, j - i);
        // (a string literal's prefix, `L"NT Kernel Logger"`: evntrace.h's KERNEL_LOGGER_NAMEW, until 2026-11-22 no constant)
        bool prefix = j < body.size() && body[j] == '"' && word == "L";
        if (prefix)
          stringPrefix = word;
        // (the size of a struct or a union by its tag, `sizeof(struct hidraw_report_descriptor)`, which Linux's _IOR and _IOWR
        // write in ioctl numbers: linux/hidraw.h's HIDIOCGRDESC, V4L2's VIDIOC_QBUF, evdev's EVIOCGID; until 2026-12-01 no
        // constant, "'HIDIOCGRDESC' is not declared", 30 of SDL3's kpp check. A tag that the headers do not define has no size.)
        bool tag = tagNext;
        size_t k = i;
        while (k > 0 && body[k - 1] == ' ')
          --k;
        tagNext = (word == "struct" || word == "union") && k > 0 && body[k - 1] == '(' && sizeofBefore(k - 1);
        // (`void` as the type of a cast to its pointer, `(void *)`: glibc's sys/mman.h `#define MAP_FAILED ((void *) -1)`,
        // which mmap returns on an error, and dlfcn.h's RTLD_DEFAULT and RTLD_NEXT; until 2026-12-02 none was a constant,
        // "'MAP_FAILED' is not declared" in libbacktrace's mmap.c, but where valueNames took `void` for a function's name,
        // as it does in libpng's `extern void ( png_set_sig_bytes) (...)`, which the game imports. Not `(void)`, a cast
        // that makes no value.)
        auto voidPointerCast = [&]()
        {
          size_t before = i, after = j;
          while (before > 0 && body[before - 1] == ' ')
            --before;
          while (after < body.size() && body[after] == ' ')
            ++after;
          if (word != "void" || before == 0 || body[before - 1] != '(' || after >= body.size() || body[after] != '*')
            return false;
          ++after;
          while (after < body.size() && body[after] == ' ')
            ++after;
          return after < body.size() && body[after] == ')';
        };
        // (and `void` in a function pointer type that a cast writes out, its result or its whole parameter list: `(void
        // (*)(int))`, `(int (*)(void))`, functionPointerType below)
        auto voidOfFunctionPointer = [&]()
        {
          size_t before = i, after = j;
          while (before > 0 && body[before - 1] == ' ')
            --before;
          while (after < body.size() && body[after] == ' ')
            ++after;
          if (word != "void" || after >= body.size())
            return false;
          if (body[after] == '(')
          {
            ++after;
            while (after < body.size() && body[after] == ' ')
              ++after;
            return after < body.size() && body[after] == '*';
          }
          if (body[after] != ')' || before == 0 || body[before - 1] != '(')
            return false;
          --before;
          while (before > 0 && body[before - 1] == ' ')
            --before;
          return before > 0 && body[before - 1] == ')';
        };
        bool known = tagNext || prefix || typeWords.count(word) || typedefs.count(word) || candidates.count(word) ||
                     values.count(word) || voidPointerCast() || voidOfFunctionPointer();
        if (tag ? !tags.count(word) : !known)
          namesKnown = false;
      }
      if (c == '(')
      {
        size_t j = i;
        while (j > 0 && body[j - 1] == ' ')
          --j;
        // (`sizeof(DLGPROC)` is no call: winuser.h's `#define DWLP_USER DWLP_DLGPROC + sizeof(DLGPROC)`)
        bool isSizeof = sizeofBefore(i);
        // (nor is a function pointer type that a cast writes out, `void (*)(int)`: the type's word before `(*`. macOS's
        // sys/signal.h `#define SIG_IGN (void (*)(int))1`, SIG_DFL and SIG_ERR too, where glibc's cast through its
        // __sighandler_t; until 2026-12-05 none was a constant, "'SIG_IGN' is not declared" in OpenTTD's osx_main.cpp)
        auto functionPointerType = [&]()
        {
          size_t start = j;
          while (start > 0 && (isalnum((unsigned char)body[start - 1]) || body[start - 1] == '_'))
            --start;
          std::string word = body.substr(start, j - start);
          size_t next = i + 1;
          while (next < body.size() && body[next] == ' ')
            ++next;
          return (word == "void" || typeWords.count(word) || typedefs.count(word)) && next < body.size() && body[next] == '*';
        };
        if (j > 0 && (isalnum((unsigned char)body[j - 1]) || body[j - 1] == '_') && !isSizeof && !functionPointerType())
          call = true; // `name(`: a function-like macro or a call, not a constant; `)(` in casts is fine
        if (isSizeof && sizeofDepth < 0)
          sizeofDepth = depth;
        ++depth;
      }
      else if (c == ')' && --depth == sizeofDepth)
        sizeofDepth = -1;
    }
    bool aliasOfInteger = integerTypes.count(body) != 0; // DBL_MANT_DIG = __DBL_MANT_DIG__
    bool aliasOfFloat = floatTypes.count(body) != 0;     // FLT_MAX = __FLT_MAX__
    // An alias of a declared function or enumerator (glibc's resolv.h `#define res_ninit
    // __res_ninit`, bits/confname.h's `#define _SC_PAGE_SIZE _SC_PAGESIZE`): a constant of its value.
    // Not a name the headers declare themselves (a self-named macro: `#define _SC_PAGESIZE _SC_PAGESIZE`).
    if (identifier(body) && body != name && values.count(body) && !values.count(name))
    {
      out += "const auto " + name + " = " + body + ";\n";
      valueAliases.insert(name);
      continue;
    }
    // A macro of a variable's name (libepoxy's `#define glBindBuffer epoxy_glBindBuffer`, a function pointer that the
    // library sets when it is first called through): a reference to the variable, which a use reads or writes where C's
    // does, never its value where the program starts. Not a name the headers declare themselves, nor one of an
    // implementation's internal variable (macOS's and FreeBSD's `#define stdin __stdinp`): the standard library spells
    // those names itself (CMac.kpp's stdin), and a reference beside it would be a second entity of the name.
    if (identifier(body) && body != name && variables.count(body) && body.rfind("__", 0) != 0 && !variables.count(name) &&
        !values.count(name) && !typedefs.count(name))
    {
      out += "auto& " + name + " = " + body + ";\n";
      continue;
    }
    if (!ok || call || (quotes != 0 && quotes != 2) || !namesKnown || listOfValues(body))
      continue;
    // (a string literal beside a name that is no literal's macro, which kpp's C would read without its value)
    if (quotes == 2 && literalBesideName(body))
      continue;
    if (!hasNumber && quotes == 0 && body.find('(') == std::string::npos && !aliasOfInteger && !aliasOfFloat)
    {
      // An alias of a macro not typed yet, typed after the others (-dM's macros come in name order:
      // curl's `#define EWOULDBLOCK WSAEWOULDBLOCK` before MinGW-w64's `#define WSAEWOULDBLOCK
      // (WSABASEERR + 35)`).
      if (candidates.count(body))
        laterAliases.emplace_back(name, body);
      continue;
    }
    // A declared type where the body shows one: a comparison, a cast, a string, a float or an integer literal. A
    // choice's or a comma expression's is kpp's type of it (`c ? 1 : 2.5` a double, `(a < b, 2.5)` too), as C's
    // conversions are kpp's, but where a comparison gives all of its value.
    std::vector<std::string> operands;
    valueOperands(body, operands);
    bool chosen = operands.size() != 1 || operands[0] != unwrapped(body);
    std::string type = "auto";
    if (std::all_of(operands.begin(), operands.end(), truthValue))
      type = "int"; // (`(Thread != FALSE)`, C's int whatever it compares; `true` printed where C prints 1)
    else if (chosen)
      type = "auto";
    else if (body.rfind("((", 0) == 0 && body.find(')') != std::string::npos)
    {
      std::string cast = body.substr(2, body.find(')') - 2);
      // (blanks around the type: winnt.h's `#define STATUS_ACCESS_VIOLATION ((DWORD   )0xC0000005L)`)
      while (!cast.empty() && cast.back() == ' ')
        cast.pop_back();
      while (!cast.empty() && cast.front() == ' ')
        cast.erase(0, 1);
      bool word = !cast.empty();
      for (char ch : cast)
        if (!(isalnum((unsigned char)ch) || ch == '_' || ch == ' '))
          word = false;
      // (not a parenthesised constant: winbase.h's `#define WAIT_OBJECT_0 ((STATUS_WAIT_0 ) + 0 )` is no cast, its type
      // the sum's; until kpp 0.2.1831 the constant's name as a type read as the constant's type)
      bool constant = candidates.count(cast) && !typeWords.count(cast) && !typedefs.count(cast);
      if (word && cast.find(' ') == std::string::npos && !constant)
        type = cast;
    }
    else if (quotes == 2 && stringLiteral(body))
      type = stringPrefix == "L" ? "wchar_t*" : "char*";
    else if (hasNumber && body.find_first_of("\"") == std::string::npos && floatingNumber(body))
      type = body.back() == 'f' || body.back() == 'F' ? "float" : "double";
    else if (hasNumber && body.find_first_not_of("0123456789xXabcdefABCDEFuUlLi()- +") == std::string::npos &&
             (body.find('i') == std::string::npos || body.find("i64") != std::string::npos || body.find("i32") != std::string::npos))
    {
      // Integer literals and their operators: C's type of them, each literal's (cIntegerLiteralKind) and the usual
      // arithmetic conversions'. (Until 2026-12-07 one without a suffix was an int, silently wrapped: glibc's `#define
      // __AUDIT_ARCH_64BIT 0x80000000` was -2147483648, so AUDIT_ARCH_X86_64 negative, `AUDIT_ARCH_X86_64 > 0` false where
      // C has it true and a u64 given it sign-extended; one with an l was a long long, of 64 bits where Windows' long has
      // 32.)
      std::optional<CIntegerKind> kind;
      for (size_t i = 0; i < body.size();)
      {
        if (!isalnum((unsigned char)body[i]))
        {
          ++i;
          continue;
        }
        size_t j = i;
        while (j < body.size() && isalnum((unsigned char)body[j]))
          ++j;
        std::optional<CIntegerKind> literal = cIntegerLiteralKind(body.substr(i, j - i), longBits);
        if (!literal)
        {
          kind.reset();
          break;
        }
        kind = kind ? commonKind(*kind, *literal) : *literal;
        i = j;
      }
      if (kind)
        type = cIntegerTypeName(*kind);
    }
    if (type == "auto" && aliasOfInteger)
      type = integerTypes[body];
    if (type == "auto" && aliasOfFloat)
      type = floatTypes[body];
    if (type == "auto" && hasNumber && quotes == 0 && !chosen)
    {
      // Names of other integer constants with numbers and operators (LLONG_MIN = (-__LONG_LONG_MAX__-1LL)): C's type
      // of them, the usual arithmetic conversions' of each literal's and constant's type (a constant of a type whose width
      // is not known here, a typedef's, is kpp's type of it: auto, as a shift's, its left operand's type). (Until
      // 2026-12-07 the widest kind seen, unsigned where any was: `(LLONG_NAME + 1u)` an unsigned long long where C has a
      // long long.)
      bool integer = body.find("<<") == std::string::npos && body.find(">>") == std::string::npos;
      std::optional<CIntegerKind> kind;
      for (size_t i = 0; i < body.size() && integer;)
      {
        char c = body[i];
        if (isalnum((unsigned char)c) || c == '_')
        {
          size_t j = i;
          while (j < body.size() && (isalnum((unsigned char)body[j]) || body[j] == '_'))
            ++j;
          std::string word = body.substr(i, j - i);
          std::optional<CIntegerKind> operand;
          if (isdigit((unsigned char)c))
            operand = cIntegerLiteralKind(word, longBits);
          else if (auto known = integerTypes.find(word); known != integerTypes.end())
            operand = cIntegerKindOf(known->second, longBits);
          if (operand)
            kind = kind ? commonKind(*kind, *operand) : *operand;
          else
            integer = false;
          i = j;
          continue;
        }
        if (c == '\'')
        {
          // (a character literal: C's int, which kpp's C reads as a char alone, so that `#define LETTER 'A'` would be a
          // char, A where C prints 65)
          for (++i; i < body.size() && body[i] != '\''; ++i)
            i += body[i] == '\\';
          ++i;
          kind = kind ? commonKind(*kind, CIntegerKind{}) : CIntegerKind{};
          continue;
        }
        if (c == '.' || c == '"')
          integer = false;
        ++i;
      }
      if (integer && kind)
        type = cIntegerTypeName(*kind);
    }
    if (type.find("int") != std::string::npos || type.find("long") != std::string::npos)
      integerTypes[name] = type;
    // (one of no type it shows too, so that an alias of it is one: winbase.h's `#define FILE_MAP_ALL_ACCESS
    // SECTION_ALL_ACCESS`, which ORs other constants' names, until 2026-11-22 none, "'FILE_MAP_ALL_ACCESS' is not declared")
    constants.insert(name);
    out += "const " + type + " " + name + " = " + body + ";\n";
  }
  // The aliases of macros typed after them, each once the macro it names is (an alias of such an
  // alias in a later round), declared after it.
  for (bool typed = true; typed;)
  {
    typed = false;
    for (auto it = laterAliases.begin(); it != laterAliases.end();)
    {
      auto integer = integerTypes.find(it->second);
      auto floating = floatTypes.find(it->second);
      if (integer == integerTypes.end() && floating == floatTypes.end() && constants.count(it->second) && it->first != it->second)
      {
        // An alias of a constant of another type it shows (minwinbase.h's `#define EXCEPTION_ACCESS_VIOLATION
        // STATUS_ACCESS_VIOLATION`, a DWORD): one of that constant's type. Until 2026-11-22 none, "'EXCEPTION_ACCESS_VIOLATION'
        // is not declared" (Unreal's AutoRTFM crash handler, GetExitCodeProcess's STILL_ACTIVE).
        out += "const auto " + it->first + " = " + it->second + ";\n";
        constants.insert(it->first);
        it = laterAliases.erase(it);
        typed = true;
        continue;
      }
      if (integer == integerTypes.end() && floating == floatTypes.end())
      {
        // (an alias of a function's or an enumerator's alias, as that one)
        if (valueAliases.count(it->second) && it->first != it->second && !values.count(it->first))
        {
          out += "const auto " + it->first + " = " + it->second + ";\n";
          valueAliases.insert(it->first);
          it = laterAliases.erase(it);
          typed = true;
          continue;
        }
        ++it;
        continue;
      }
      std::string type = integer != integerTypes.end() ? integer->second : floating->second;
      out += "const " + type + " " + it->first + " = " + it->second + ";\n";
      (integer != integerTypes.end() ? integerTypes : floatTypes)[it->first] = type;
      it = laterAliases.erase(it);
      typed = true;
    }
  }
  // The static initializers in braces (bracedInitializers), each a constant of the type that POSIX names it for: its
  // name in lower case, with `_t` for its `_INIT` or `_INITIALIZER` (PTHREAD_ONCE_INIT pthread_once_t's,
  // PTHREAD_MUTEX_INITIALIZER pthread_mutex_t's), where the headers declare that type and each of the list's values is
  // a number, a constant, NULL (kpp's nullptr) or a list of such values in braces of its own, the braces kept where C
  // has them: glibc's `#define PTHREAD_MUTEX_INITIALIZER { { __PTHREAD_MUTEX_INITIALIZER (PTHREAD_MUTEX_TIMED_NP) } }`,
  // a union's first member, a struct whose last member is a struct of two pointers, `{ 0, 0 }`. C code initializes a
  // declaration of the type with it: FreeBSD's pthread.h has `#define PTHREAD_ONCE_INIT { PTHREAD_NEEDS_INIT, NULL }`
  // (glibc's is 0), which OpenSSL's crypto.h names, `#define CRYPTO_ONCE_STATIC_INIT PTHREAD_ONCE_INIT`. Until 2026-12-08
  // none was a constant: "'PTHREAD_ONCE_INIT' is not declared", 33 times in OpenSSL's conversion for FreeBSD; until
  // 2026-12-19 a list of lists was none, "'PTHREAD_MUTEX_INITIALIZER' is not declared", 10 times in Blender's.
  for (const auto& [name, body] : bracedInitializers)
  {
    std::string base = name;
    for (std::string suffix : {"_INITIALIZER", "_INIT"})
      if (base.size() > suffix.size() && base.compare(base.size() - suffix.size(), suffix.size(), suffix) == 0)
      {
        base.resize(base.size() - suffix.size());
        break;
      }
    std::string type;
    for (char ch : base)
      type += char(tolower((unsigned char)ch));
    type += "_t";
    if (base == name || !typedefs.count(type))
      continue;
    // The list in braces from open on as kpp's C writes it (out), past its `}` (at); false where a value is none of
    // those or the braces do not close.
    std::function<bool(size_t&, std::string&)> list = [&](size_t& at, std::string& written)
    {
      written += '{';
      ++at; // (the `{`)
      bool first = true;
      for (;;)
      {
        while (at < body.size() && body[at] == ' ')
          ++at;
        if (at >= body.size())
          return false;
        if (body[at] == '}')
        {
          ++at;
          written += '}';
          return !first; // (no empty list: C has none before C23)
        }
        if (!first)
          written += ", ";
        first = false;
        if (body[at] == '{')
        {
          if (!list(at, written))
            return false;
        }
        else
        {
          size_t end = body.find_first_of(",{}", at);
          if (end == std::string::npos)
            return false;
          std::string value = body.substr(at, end - at);
          value.erase(value.find_last_not_of(' ') + 1);
          at = end;
          std::string number = value.size() > 1 && value[0] == '-' ? value.substr(1) : value;
          // (NULL, also as stddef.h's body, `((void *)0)`, which a body expanded for a call it makes has: glibc's
          // `{ 0, NULL }` in a function-like macro)
          if (value == "NULL" || nullPointer(value))
            value = "nullptr";
          else if (identifier(value))
          {
            if (!constants.count(value) && !integerTypes.count(value) && !floatTypes.count(value) && !values.count(value) &&
                !valueAliases.count(value))
              return false;
          }
          else if (number.empty() || !isdigit((unsigned char)number[0]) ||
                   (number.find_first_not_of("0123456789xXabcdefABCDEFuUlL") != std::string::npos && !floatLiteral(number)))
            return false;
          written += value;
        }
        while (at < body.size() && body[at] == ' ')
          ++at;
        if (at < body.size() && body[at] == ',') // (also the comma after the last value)
          ++at;
        else if (at >= body.size() || body[at] != '}')
          return false;
      }
    };
    size_t at = 0;
    std::string written;
    if (!list(at, written) || at != body.size())
      continue;
    out += "const " + type + " " + name + " = " + written + ";\n";
    constants.insert(name);
  }
  return out;
}

std::string windowsSetjmpMacros(const std::string& defines, const std::set<std::string>& functions, const std::set<std::string>& typedefs)
{
  std::map<std::string, std::string> objects; // the object-like macros' bodies (the UCRT's `#define _setjmp __intrinsic_setjmpex`)
  std::vector<std::array<std::string, 3>> setjmps; // the function-like setjmp and setjmpex: name, parameters, body
  for (size_t p = 0; p < defines.size();)
  {
    size_t end = defines.find('\n', p);
    if (end == std::string::npos)
      end = defines.size();
    std::string line = defines.substr(p, end - p);
    p = end + 1;
    size_t nameEnd = line.rfind("#define ", 0) == 0 ? line.find_first_of(" (", 8) : std::string::npos;
    if (nameEnd == std::string::npos)
      continue;
    std::string name = line.substr(8, nameEnd - 8);
    size_t close = line.find(')', nameEnd);
    if (line[nameEnd] == ' ')
      objects[name] = line.substr(nameEnd + 1);
    else if ((name == "setjmp" || name == "setjmpex") && close != std::string::npos)
      setjmps.push_back({name, line.substr(nameEnd + 1, close - nameEnd - 1), line.substr(close + 1)});
  }
  auto squeezed = [](std::string s)
  {
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == ' ' || c == '\t' || c == '\r'; }), s.end());
    return s;
  };
  auto identifier = [](const std::string& s)
  {
    return !s.empty() && !isdigit((unsigned char)s[0]) &&
           std::all_of(s.begin(), s.end(), [](char c) { return isalnum((unsigned char)c) || c == '_'; });
  };
  std::string out;
  for (const auto& [name, parameters, body] : setjmps)
  {
    std::string parameter = squeezed(parameters), call = squeezed(body);
    std::string frame = "((" + parameter + "),__builtin_frame_address(0))";
    if (!identifier(parameter) || call.size() <= frame.size() || call.compare(call.size() - frame.size(), frame.size(), frame) != 0)
      continue;
    std::string callee = call.substr(0, call.size() - frame.size());
    for (int depth = 0; depth < 8 && objects.count(callee); ++depth)
      callee = squeezed(objects[callee]);
    if (identifier(callee) && functions.count(callee) && !functions.count(name) && typedefs.count("jmp_buf"))
      out += "int " + name + "(jmp_buf __kpp_buffer) __asm__(\"" + callee + "\") __attribute__((__returns_twice__));\n";
  }
  return out.empty() ? out : "\n// MinGW-w64's setjmp macros, as functions of one parameter (windowsSetjmpMacros).\n" + out;
}

LexResult lexInChunks(std::string_view text, SymbolTable& symbols, unsigned threads)
{
  const size_t piece = 256 * 1024;
  std::vector<size_t> starts{0};
  for (size_t at = piece; at < text.size();)
  {
    size_t nl = text.find('\n', at);
    while (nl != std::string_view::npos && nl > 0 && (text[nl - 1] == '\\' || (text[nl - 1] == '\r' && nl > 1 && text[nl - 2] == '\\')))
      nl = text.find('\n', nl + 1);
    if (nl == std::string_view::npos || nl + 1 >= text.size())
      break;
    starts.push_back(nl + 1);
    at = nl + 1 + piece;
  }
  if (starts.size() == 1)
    return lex(text, symbols);
  std::vector<LexResult> parts(starts.size());
  parallelFor(starts.size(), threads, [&](size_t k)
  {
    size_t from = starts[k], to = k + 1 < starts.size() ? starts[k + 1] : text.size();
    std::string copy(text.substr(from, to - from));
    parts[k] = lex(copy, symbols);
    for (Token& t : parts[k].tokens)
      t.offset += uint32_t(from);
  });
  LexResult whole;
  size_t count = 0;
  for (const LexResult& r : parts)
    count += r.tokens.size();
  whole.tokens.reserve(count);
  for (size_t k = 0; k < parts.size(); ++k)
  {
    std::vector<Token>& tokens = parts[k].tokens;
    if (k + 1 < parts.size() && !tokens.empty() && tokens.back().getKind() == TokenKind::End)
      tokens.pop_back(); // only the last piece ends the text
    whole.tokens.insert(whole.tokens.end(), tokens.begin(), tokens.end());
    whole.lineCount += parts[k].lineCount;
    whole.errorCount += parts[k].errorCount;
  }
  return whole;
}

// glibc's assert in C with GCC's extensions (assert.h: `((void) sizeof ((e) ? 1 : 0), __extension__ ({ if (e) ; else
// __assert_fail (#e, __FILE__, __LINE__, __extension__ __PRETTY_FUNCTION__); }))`), a statement expression, which the
// import's parse does not read, written as its strict C branch has it, `((e) ? (void) 0 : __assert_fail (...))`, with C's
// __func__ for GCC's __PRETTY_FUNCTION__ (in C the same name): the inline function of a header that asserts in a build
// without NDEBUG was lost, and with it, as the parse recovered, the declaration after it (Python's Py_SIZE and 60 more
// inline functions in Blender's debug build, and _Py_IsImmortal, which Py_DECREF calls). The sizeof before it stays, as
// glibc has it: it evaluates nothing.
static std::string withGlibcAssertsAsConditionals(const std::string& text)
{
  if (text.find("__assert_fail") == std::string::npos)
    return text;
  auto identChar = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
  // (past the spaces at i, then the word or punctuation w, then the spaces after it; npos where w is not there)
  auto expect = [&](size_t i, std::string_view w) -> size_t
  {
    while (i < text.size() && isspace((unsigned char)text[i]))
      ++i;
    if (text.compare(i, w.size(), w) != 0 || (identChar(w.back()) && i + w.size() < text.size() && identChar(text[i + w.size()])))
      return std::string::npos;
    return i + w.size();
  };
  // (the `)` that closes the `(` at open, past string and character literals; npos where the text ends first)
  auto closing = [&](size_t open) -> size_t
  {
    int depth = 0;
    for (size_t i = open; i < text.size(); ++i)
    {
      char c = text[i];
      if (c == '"' || c == '\'')
      {
        for (++i; i < text.size() && text[i] != c; ++i)
          if (text[i] == '\\')
            ++i;
        continue;
      }
      if (c == '(')
        ++depth;
      else if (c == ')' && --depth == 0)
        return i;
    }
    return std::string::npos;
  };
  std::string out;
  size_t from = 0;
  for (size_t at = text.find("__extension__"); at != std::string::npos; at = text.find("__extension__", at + 1))
  {
    if (at > 0 && identChar(text[at - 1]))
      continue;
    size_t i = expect(at, "__extension__");
    i = i == std::string::npos ? i : expect(i, "(");
    i = i == std::string::npos ? i : expect(i, "{");
    i = i == std::string::npos ? i : expect(i, "if");
    size_t open = i == std::string::npos ? i : expect(i, "(");
    if (open == std::string::npos)
      continue;
    --open;
    size_t close = closing(open);
    i = close == std::string::npos ? close : expect(close + 1, ";");
    i = i == std::string::npos ? i : expect(i, "else");
    i = i == std::string::npos ? i : expect(i, "__assert_fail");
    size_t argsOpen = i == std::string::npos ? i : expect(i, "(");
    if (argsOpen == std::string::npos)
      continue;
    --argsOpen;
    size_t argsClose = closing(argsOpen);
    i = argsClose == std::string::npos ? argsClose : expect(argsClose + 1, ";");
    i = i == std::string::npos ? i : expect(i, "}");
    size_t end = i == std::string::npos ? i : expect(i, ")");
    if (end == std::string::npos)
      continue;
    std::string args = text.substr(argsOpen, argsClose + 1 - argsOpen);
    for (size_t f = args.find("__PRETTY_FUNCTION__"); f != std::string::npos; f = args.find("__PRETTY_FUNCTION__", f))
    {
      size_t start = f;
      if (size_t before = args.find_last_not_of(" \t\r\n", f - 1); before != std::string::npos && before >= 12 &&
                                                                     args.compare(before - 12, 13, "__extension__") == 0)
        start = before - 12;
      args.replace(start, f + 19 - start, "__func__");
      f = start + 8;
    }
    out.append(text, from, at - from);
    out += "((" + text.substr(open + 1, close - open - 1) + ") ? (void) 0 : __assert_fail " + args + ")";
    from = end;
    at = end - 1;
  }
  if (from == 0)
    return text;
  out.append(text, from, std::string::npos);
  return out;
}

std::string vaListForSysV(const std::string& text, bool aapcs64)
{
  const std::string from = "__builtin_va_list", to = "__kpp_va_list";
  std::string out = aapcs64 ? "typedef struct __kpp_va_list_tag { void* __stack; void* __gr_top; void* __vr_top; int __gr_offs; int __vr_offs; } "
                              "__kpp_va_list;\n"
                            : "typedef struct __kpp_va_list_tag { unsigned int gp_offset; unsigned int fp_offset; void* overflow_arg_area; "
                              "void* reg_save_area; } __kpp_va_list[1];\n";
  out.reserve(text.size() + out.size());
  auto word = [&](size_t i) { return i < text.size() && (isalnum((unsigned char)text[i]) || text[i] == '_'); };
  for (size_t i = 0; i < text.size();)
  {
    if (text.compare(i, from.size(), from) == 0 && !(i > 0 && word(i - 1)) && !word(i + from.size()))
    {
      out += to;
      i += from.size();
    }
    else
      out += text[i++];
  }
  return out;
}

std::string clangToolchain(const std::string& clang, const std::string& includeArgs)
{
  std::string out;
  FILE* pipe = host::openPipe("\"" + clang + "\" -x c -E -v" + includeArgs + " " + host::nullDevice() + " -o " + host::nullDevice() + " 2>&1", "r");
  if (!pipe)
    return out;
  bool list = false;
  std::string line;
  char chunk[4096];
  while (fgets(chunk, sizeof chunk, pipe))
  {
    line += chunk;
    if (line.back() != '\n' && !feof(pipe))
      continue; // the cc1 line is longer than a chunk
    std::string s = std::move(line);
    line.clear();
    // ("clang version 19.1.5", or a distribution's: "Ubuntu clang version 18.1.3 (1ubuntu1)")
    if (s.find("clang version") != std::string::npos && s.find("-cc1") == std::string::npos)
      out += s;
    else if (s.find("-cc1") != std::string::npos)
    {
      // The command line's other options name the working directory: only these two.
      for (const char* option : {"-triple ", "-fms-compatibility-version="})
        if (size_t at = s.find(option); at != std::string::npos)
          out += s.substr(at, s.find(' ', at + strlen(option)) - at) + "\n";
    }
    else if (s.rfind("#include <...>", 0) == 0)
      list = true;
    else if (s.rfind("End of search list", 0) == 0)
      list = false;
    else if (list)
      out += s;
  }
  host::closePipe(pipe);
  return out;
}

// The `#pragma pack` state of the preprocessed text given to each struct and union it applies to:
// a definition under pack(n) reads `struct __kpp_pack(n) Name {`, which the parser keeps on the class
// and buildStruct lays out by. Every form of MSVC's and clang's, and an error (returned) for what is
// not understood: a pack, or another pragma that changes a layout, is never skipped.
std::string applyPragmaPack(std::string& text)
{
  struct Pushed
  {
    int value;
    std::string label;
  };
  std::vector<Pushed> stack;
  int current = 0; // 0: the target's default
  std::string out;
  out.reserve(text.size() + text.size() / 16);
  auto identChar = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
  auto validValue = [](int n) { return n == 1 || n == 2 || n == 4 || n == 8 || n == 16; };
  // One `#pragma pack(...)`'s arguments, split at commas, spaces gone.
  auto applyPack = [&](const std::string& line, size_t open) -> std::string
  {
    size_t close = line.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open)
      return "`" + line + "` is no form of #pragma pack kpp knows";
    std::vector<std::string> arguments(1);
    for (size_t i = open + 1; i < close; ++i)
      if (line[i] == ',')
        arguments.emplace_back();
      else if (!isspace((unsigned char)line[i]))
        arguments.back() += line[i];
    if (arguments.size() == 1 && arguments[0].empty())
      arguments.clear();
    auto number = [](const std::string& s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return isdigit((unsigned char)c); }); };
    if (arguments.empty())
    {
      current = 0;
      return "";
    }
    const std::string& action = arguments[0];
    if (action == "show" && arguments.size() == 1)
      return "";
    if (number(action) && arguments.size() == 1)
    {
      if (!validValue(atoi(action.c_str())))
        return "`" + line + "`: a packing is 1, 2, 4, 8 or 16";
      current = atoi(action.c_str());
      return "";
    }
    if ((action != "push" && action != "pop") || arguments.size() > 3)
      return "`" + line + "` is no form of #pragma pack kpp knows";
    std::string label;
    int value = -1;
    for (size_t i = 1; i < arguments.size(); ++i)
      if (number(arguments[i]) && i + 1 == arguments.size())
        value = atoi(arguments[i].c_str());
      else if (!arguments[i].empty() && i == 1 && !isdigit((unsigned char)arguments[i][0]))
        label = arguments[i];
      else
        return "`" + line + "` is no form of #pragma pack kpp knows";
    if (value != -1 && !validValue(value))
      return "`" + line + "`: a packing is 1, 2, 4, 8 or 16";
    if (action == "push")
      stack.push_back({current, label});
    else if (label.empty())
    {
      if (!stack.empty())
      {
        current = stack.back().value;
        stack.pop_back();
      }
    }
    else
    {
      // Back to the entry of that label, which goes too; with none, as clang, nothing changes.
      size_t at = stack.size();
      while (at > 0 && stack[at - 1].label != label)
        --at;
      if (at > 0)
      {
        current = stack[at - 1].value;
        stack.resize(at - 1);
      }
    }
    if (value != -1)
      current = value;
    return "";
  };
  bool lineStart = true;
  for (size_t i = 0; i < text.size();)
  {
    char c = text[i];
    if (c == '\n')
      lineStart = true;
    else if (lineStart && c == '#')
    {
      size_t end = std::min(text.find('\n', i), text.size());
      std::string line = text.substr(i, end - i);
      while (!line.empty() && isspace((unsigned char)line.back()))
        line.pop_back();
      size_t word = line.find_first_not_of(" \t", 1);
      if (word != std::string::npos && line.compare(word, 6, "pragma") == 0)
      {
        size_t name = line.find_first_not_of(" \t", word + 6);
        size_t nameEnd = name;
        while (nameEnd < line.size() && identChar(line[nameEnd]))
          ++nameEnd;
        std::string pragma = name == std::string::npos ? "" : line.substr(name, nameEnd - name);
        if (pragma == "pack")
        {
          size_t open = line.find_first_not_of(" \t", nameEnd);
          std::string problem = applyPack(line, open != std::string::npos && line[open] == '(' ? open : std::string::npos);
          if (!problem.empty())
            return problem;
        }
        else if (pragma == "options")
        {
          // Apple's `#pragma options align=`: power and natural are the layout every struct has anyway on
          // the targets kpp builds for (CoreServices' headers bracket their structs with align=power ...
          // align=reset), and reset returns to what was before, which is that layout too, since the two
          // that change it (mac68k, packed) are errors here.
          std::string rest = line.substr(nameEnd);
          rest.erase(std::remove_if(rest.begin(), rest.end(), [](char ch) { return ch == ' ' || ch == '\t'; }), rest.end());
          if (rest != "align=power" && rest != "align=natural" && rest != "align=reset")
            return "`" + line + "` changes how structs are laid out, which kpp does not do";
        }
        else if (pragma == "ms_struct" || pragma == "align")
          return "`" + line + "` changes how structs are laid out, which kpp does not do";
      }
      out.append(text, i, end - i);
      i = end;
      continue;
    }
    else if (!isspace((unsigned char)c))
      lineStart = false;
    if (c == '"' || c == '\'')
    {
      size_t from = i;
      for (++i; i < text.size() && text[i] != c && text[i] != '\n'; ++i)
        if (text[i] == '\\')
          ++i;
      i = std::min(i + 1, text.size());
      out.append(text, from, i - from);
      continue;
    }
    if (!identChar(c))
    {
      out += c;
      ++i;
      continue;
    }
    size_t from = i;
    while (i < text.size() && identChar(text[i]))
      ++i;
    std::string_view word(text.data() + from, i - from);
    out += word;
    if (current == 0 || (word != "struct" && word != "union"))
      continue;
    // A definition? `struct`, its attributes, its name, `{`; anything else names a struct.
    size_t at = i;
    for (;;)
    {
      while (at < text.size() && isspace((unsigned char)text[at]))
        ++at;
      size_t nameEnd = at;
      while (nameEnd < text.size() && identChar(text[nameEnd]))
        ++nameEnd;
      if (nameEnd == at)
        break;
      at = nameEnd;
      while (at < text.size() && isspace((unsigned char)text[at]))
        ++at;
      if (at < text.size() && text[at] == '(')
      {
        int depth = 0;
        do
        {
          depth += text[at] == '(' ? 1 : text[at] == ')' ? -1 : 0;
          ++at;
        } while (depth > 0 && at < text.size());
      }
    }
    if (at < text.size() && text[at] == '{')
      out += " __kpp_pack(" + std::to_string(current) + ")";
  }
  text = std::move(out);
  return "";
}

bool sameWrittenType(const Type* a, const Type* b)
{
  if (!a || !b || a->kind != b->kind)
    return false;
  switch (a->kind)
  {
    case NodeKind::BuiltinType:
    {
      auto* x = static_cast<const BuiltinType*>(a);
      auto* y = static_cast<const BuiltinType*>(b);
      return x->keyword == y->keyword && x->longCount == y->longCount && x->isUnsigned == y->isUnsigned && x->isSigned == y->isSigned;
    }
    case NodeKind::ConstType:
    {
      auto* x = static_cast<const ConstType*>(a);
      auto* y = static_cast<const ConstType*>(b);
      return x->isConst == y->isConst && x->isVolatile == y->isVolatile && sameWrittenType(x->inner, y->inner);
    }
    case NodeKind::PointerType:
      return sameWrittenType(static_cast<const PointerType*>(a)->pointee, static_cast<const PointerType*>(b)->pointee);
    case NodeKind::NamedType:
    {
      const QualifiedName& x = static_cast<const NamedType*>(a)->name;
      const QualifiedName& y = static_cast<const NamedType*>(b)->name;
      if (x.global != y.global || x.typeQualifier || y.typeQualifier || x.parts.size() != y.parts.size())
        return false;
      for (size_t i = 0; i < x.parts.size(); ++i)
        if (x.parts[i].symbol != y.parts[i].symbol || x.parts[i].special || y.parts[i].special || x.parts[i].hasTemplateArgs ||
            y.parts[i].hasTemplateArgs)
          return false;
      return true;
    }
    default:
      return false;
  }
}

size_t leaveOutLibraryFunctions(std::vector<std::unique_ptr<ParsedFile>>& parsed, ParsedFile& imported, const SymbolTable& symbols,
                                std::vector<std::string>& names)
{
  std::unordered_map<uint32_t, std::vector<const FunctionDecl*>> library;
  for (const std::unique_ptr<ParsedFile>& p : parsed)
    if (p->isLibrary && !p->isImported)
      for (Decl* d : p->decls)
        if (d->kind == NodeKind::FunctionDecl && d->templateParams.empty() && !d->when && !d->filePrivate && !(d->flags & DF_ExternC))
        {
          auto* f = static_cast<const FunctionDecl*>(d);
          if (f->name.parts.size() == 1 && !f->name.global && !f->name.last().special && !f->name.last().hasTemplateArgs)
            library[f->name.last().symbol].push_back(f);
        }
  // The library's function of the C declaration's name and parameter types, clib's (at global scope) before std's, or null.
  auto declaredByLibrary = [&](const FunctionDecl* c) -> const FunctionDecl*
  {
    if (c->name.parts.size() != 1 || c->name.last().special)
      return nullptr;
    auto it = library.find(c->name.last().symbol);
    if (it == library.end())
      return nullptr;
    const FunctionDecl* found = nullptr;
    for (const FunctionDecl* f : it->second)
    {
      if (f->params.size() != c->params.size() || (f->flags & DF_Variadic) != (c->flags & DF_Variadic))
        continue;
      bool same = true;
      for (size_t i = 0; i < f->params.size() && same; ++i)
        same = f->params[i]->kind == NodeKind::ParamDecl && c->params[i]->kind == NodeKind::ParamDecl &&
               sameWrittenType(static_cast<const ParamDecl*>(f->params[i])->type, static_cast<const ParamDecl*>(c->params[i])->type);
      if (same && (!found || f->file->libraryScope == UINT32_MAX))
        found = f;
    }
    return found;
  };
  size_t kept = 0, leftOut = 0;
  std::set<std::string> leftOutNames;
  std::set<uint32_t> declaredThere;
  for (Decl* d : imported.decls)
  {
    const FunctionDecl* f = d->kind == NodeKind::FunctionDecl ? declaredByLibrary(static_cast<const FunctionDecl*>(d)) : nullptr;
    if (!f)
    {
      imported.decls.data[kept++] = d;
      continue;
    }
    ++leftOut;
    uint32_t symbol = static_cast<const FunctionDecl*>(d)->name.last().symbol;
    leftOutNames.insert(std::string(symbols.name(symbol)));
    // The library's function in std (Windows' getenv, FilesWindows.kpp) is no name of the code outside std, where C's
    // was: the import declares it there, once, as `using std::getenv;` would, and a C call of it is the library's too.
    if (f->file->libraryScope != UINT32_MAX && declaredThere.insert(symbol).second)
    {
      auto* u = imported.arena.make<UsingNameDecl>();
      u->kind = NodeKind::UsingNameDecl;
      u->token = d->token;
      u->endToken = d->endToken;
      u->file = &imported;
      u->parent = d->parent;
      u->access = d->access;
      NamePart parts[2];
      parts[0].symbol = f->file->libraryScope;
      parts[1].symbol = symbol;
      u->name.parts.data = imported.arena.array(parts, 2);
      u->name.parts.count = 2;
      imported.decls.data[kept++] = u;
    }
  }
  imported.decls.count = uint32_t(kept);
  names.assign(leftOutNames.begin(), leftOutNames.end());
  return leftOut;
}

// Whether file is a used library's: under one of the --library-root directories (or that file).
static bool inUsedLibrary(const std::filesystem::path& file, const Options& options)
{
  // (both absolute, links followed and Windows' letter case as the disk has it: a relative or
  // differently written root never makes a library's file the program's)
  std::error_code ec;
  std::filesystem::path at = std::filesystem::weakly_canonical(std::filesystem::absolute(file, ec), ec);
  if (at.empty())
    at = std::filesystem::absolute(file, ec).lexically_normal();
  for (const Options::LibraryRoot& l : options.libraryRoots)
  {
    std::error_code ec2;
    std::filesystem::path dir = std::filesystem::weakly_canonical(std::filesystem::absolute(l.dir, ec2), ec2);
    if (dir.empty())
      dir = std::filesystem::absolute(l.dir, ec2).lexically_normal();
    std::filesystem::path relative = at.lexically_relative(dir);
    if (!relative.empty() && *relative.begin() != "..")
      return true;
  }
  return false;
}

// A header's name as the include directories have it (sys/socket.h, winsock2.h): relative, with no
// drive, no `..` and nothing a path could reach another directory through.
static bool isHeaderName(const std::string& path)
{
  if (path.empty() || path[0] == '/' || path[0] == '\\' || path.find(':') != std::string::npos)
    return false;
  size_t start = 0;
  while (start <= path.size())
  {
    size_t end = path.find_first_of("/\\", start);
    if (end == std::string::npos)
      end = path.size();
    std::string_view part(path.data() + start, end - start);
    if (part.empty() || part == "..")
      return false;
    start = end + 1;
  }
  return true;
}

std::string importIncludeArgs(const Options& options)
{
  // The include directories as absolute paths, in the key and on clang's command line: a relative
  // `--cinclude native\include` names another directory in every worktree.
  std::error_code ec;
  // Another target's headers: clang preprocesses them for it, from its sysroot (in the key too).
  std::string includeArgs = targetFlags(options);
  if (!options.target.msvc() && !options.sysroot.empty())
    includeArgs += " \"--sysroot=" + options.sysroot + "\"";
  // glibc's headers as g++ and clang++ read them for C++ (libstdc++ needs _GNU_SOURCE): GNU's own
  // functions (pthread_setname_np, which the game's Linux code calls) and GNU's variants where
  // POSIX has another (strerror_r's char*), the declarations C++ code on Linux is written against
  // (design.md, "Targets and hosts").
  if (options.target.os == Target::Os::Linux)
    includeArgs += " -D_GNU_SOURCE";
  // Windows' headers found without case on a Linux or FreeBSD host, as on Windows (<Windows.h> of
  // MinGW-w64's windows.h: source.cpp's headerCaseOverlay); nothing on a Windows host.
  if (options.target.windows())
    includeArgs += headerCaseOverlay(clangPath(), options.target.triple);
  for (const std::string& dir : options.cIncludeDirs)
  {
    std::filesystem::path absolute = std::filesystem::absolute(dir, ec);
    includeArgs += " -I\"" + (ec ? dir : absolute.lexically_normal().string()) + "\"";
  }
  return includeArgs;
}

ImportToolchain::ImportToolchain(const std::vector<SourceFile>& files, const Options& options)
{
  // (the options copied: the thread outlives no source, but the caller goes on with its own)
  thread = std::thread([this, &files, options = options]
  {
    // An import as it is written, `extern "C" import "header.h";`. One spelled another way (a comment
    // between the words) starts nothing here, and importCHeaders asks clang itself, as it did.
    for (const SourceFile& file : files)
      if (file.text.find("extern \"C\" import") != std::string::npos)
      {
        clang = platformClangPath(); // (the headers are the platform's: Xcode's clang reads them under --toolchain xcode)
        includeArgs = importIncludeArgs(options);
        toolchain = clangToolchain(clang, includeArgs);
        asked = true;
        return;
      }
  });
}

ImportToolchain::~ImportToolchain()
{
  if (thread.joinable())
    thread.join();
}

bool ImportToolchain::take()
{
  if (thread.joinable())
    thread.join();
  return asked;
}

// Where the import cache keeps the imports, each in files named by its key.
static std::filesystem::path importCache()
{
  std::error_code ec;
  std::filesystem::path cache = std::filesystem::temp_directory_path(ec) / "kpp-imports";
  std::filesystem::create_directories(cache, ec);
  return cache;
}

// An import's text lexed and parsed in C mode, as the program's file number index (tag: ParsedFile::lambdaTag).
static std::unique_ptr<ParsedFile> parseImport(const SourceFile& source, LexResult& lexed, SymbolTable& symbols, size_t index, uint32_t tag,
                                               unsigned threads)
{
  lexed = lexInChunks(source.text, symbols, threads);
  // A C name that is a C++ keyword (Xlib's `int class;` in Visual and XVisualInfo, its XColormapEvent's `int new;`,
  // libdrm's drm_buf_map's `void *virtual;`) is the name with a `_` after it, as the conversion writes a C file's
  // (`vinfo->class_`): the keyword ended the declaration, and the import could not read the struct (cImportKeywordsAsNames).
  // A function or a variable of such a name would link by that name too: no import has one.
  cImportKeywordsAsNames(lexed.tokens, source.text, symbols);
  auto parsed = std::make_unique<ParsedFile>();
  parsed->path = source.path.string();
  parsed->index = uint32_t(index);
  parsed->lambdaTag = tag;
  parsed->isImported = true;
  parseFile(lexed.tokens, source.text, symbols, *parsed, Dialect::C, nullptr);
  return parsed;
}

EarlyImport::EarlyImport(const std::vector<SourceFile>& files, const Options& options, SymbolTable& symbols, uint32_t tag)
{
  constexpr size_t LARGE = 8 << 20; // bytes of sources: a few dozen ms of lexing and parsing
  size_t bytes = 0;
  for (const SourceFile& file : files)
    bytes += file.text.size();
  if (bytes < LARGE || options.threads < 2)
    return;
  // The program, as its builds are told apart: what it is made from and where to.
  std::error_code ec;
  std::string program = "kpp program 1\n" + std::filesystem::absolute(options.exe, ec).lexically_normal().string();
  for (const std::filesystem::path& root : options.roots)
    program += "\n" + std::filesystem::absolute(root, ec).lexically_normal().string();
  uint64_t hash = 1469598103934665603ull;
  for (unsigned char c : program)
    hash = (hash ^ c) * 1099511628211ull;
  char name[32];
  snprintf(name, sizeof name, "%016llx.last", (unsigned long long)hash);
  notedIn = importCache() / name;
  thread = std::thread([this, &symbols, tag, index = files.size(), threads = std::min(options.threads, 4u)]
  {
    noted = readWholeFile(notedIn);
    std::filesystem::path cached = importCache() / (noted + ".i");
    std::error_code ec;
    if (noted.empty() || !std::filesystem::exists(cached, ec) || !headersUnchanged(importCache() / (noted + ".deps")))
      return;
    source.path = "<imported C headers>";
    source.text = readWholeFile(cached);
    source.text.reserve(source.text.size() + 1);
    parsed = parseImport(source, lexed, symbols, index, tag, threads);
  });
}

EarlyImport::~EarlyImport()
{
  if (thread.joinable())
    thread.join();
}

bool EarlyImport::take(const std::string& key, size_t index)
{
  if (thread.joinable())
    thread.join();
  return parsed && noted == key && parsed->index == index;
}

void EarlyImport::note(const std::string& key) const
{
  if (notedIn.empty() || noted == key)
    return;
  // (written beside its place, then renamed: another build of the program may read it)
  std::filesystem::path own = notedIn;
  own += "." + std::to_string(host::processId());
  if (FILE* out = fopen(own.string().c_str(), "wb"))
  {
    fwrite(key.data(), 1, key.size(), out);
    fclose(out);
    std::error_code ec;
    std::filesystem::rename(own, notedIn, ec);
    if (ec)
      std::filesystem::remove(own, ec);
  }
}

void importCHeaders(std::vector<SourceFile>& files, std::vector<LexResult>& lexed, std::vector<std::unique_ptr<ParsedFile>>& parsed,
                    SymbolTable& symbols, const Options& options, ImportToolchain* early, EarlyImport* beside, uint32_t tag)
{
  // A place in the program's files, as a message names it.
  auto placeOf = [&](size_t file, uint32_t offset)
  {
    const std::string& text = files[file].text;
    return files[file].path.string() + ":" + std::to_string(1 + size_t(std::count(text.begin(), text.begin() + offset, '\n')));
  };
  std::vector<std::string> headers;
  std::vector<std::pair<size_t, uint32_t>> importedAt; // each header's first `extern "C" import`
  bool refused = false;                // a used library's import of a file outside the include directories
  std::map<std::string, std::pair<std::string, std::string>> defines; // `extern "C" define`: name -> (value, where first)
  for (size_t i = 0; i < parsed.size(); ++i)
    for (Decl* d : parsed[i]->asksForC ? parsed[i]->decls : Span<Decl*>{})
      if (d->kind == NodeKind::ImportDecl && static_cast<ImportDecl*>(d)->isDefine)
      {
        // `extern "C" define NAME = value;` (design.md 5): the whole program's, one value of a name wherever it is written
        const std::vector<Token>& tokens = lexed[i].tokens;
        auto* def = static_cast<ImportDecl*>(d);
        const Token& name = tokens[def->pathToken];
        std::string spelled = files[i].text.substr(name.offset, name.length), value;
        if (def->pathToken + 1 < tokens.size() && tokens[def->pathToken + 1].is(P::Assign) && def->endToken >= 1 && def->endToken - 1 < tokens.size())
        {
          uint32_t from = tokens[def->pathToken + 2].offset, to = tokens[def->endToken - 1].offset;
          value = to > from ? files[i].text.substr(from, to - from) : std::string();
          while (!value.empty() && isspace((unsigned char)value.back()))
            value.pop_back();
        }
        std::string at = placeOf(i, name.offset);
        auto [it, added] = defines.emplace(spelled, std::make_pair(value, at));
        if (!added && it->second.first != value)
        {
          fprintf(stderr, "%s: error: `extern \"C\" define %s` is %s here and %s at %s: the C headers are preprocessed once, with one value of each name\n",
                  at.c_str(), spelled.c_str(), value.empty() ? "empty" : value.c_str(), it->second.first.empty() ? "empty" : it->second.first.c_str(),
                  it->second.second.c_str());
          refused = true;
        }
      }
      else if (d->kind == NodeKind::ImportDecl)
      {
        const Token& t = lexed[i].tokens[static_cast<ImportDecl*>(d)->pathToken];
        std::string path = files[i].text.substr(t.offset + 1, t.length - 2);
        // A used library's import (a file under a --library-root) names a header the include
        // directories have: a relative path without `..` or a drive, which clang finds only in the
        // target's system directories and the project's own --cinclude ones, never a file elsewhere
        // on the disk (kovarex, 2026-11-11; design.md 12, "What a library's build.kpp can do").
        if (!isHeaderName(path) && inUsedLibrary(files[i].path, options))
        {
          fprintf(stderr, "%s: error: a library imports the C header \"%s\": a library's import names a header of the include "
                          "directories (a relative path without .. or a drive), never a file elsewhere on the disk\n",
                  placeOf(i, t.offset).c_str(), path.c_str());
          refused = true;
          continue;
        }
        if (std::find(headers.begin(), headers.end(), path) == headers.end())
        {
          headers.push_back(path);
          importedAt.push_back({i, t.offset});
        }
      }
  if (refused)
  {
    codegenExit = 1;
    return;
  }
  if (headers.empty())
    return;
  auto importStart = std::chrono::steady_clock::now();
  std::string wrapper = "#define WIN32_LEAN_AND_MEAN\n#define NOMINMAX\n#define _USE_MATH_DEFINES\n";
  for (const auto& [name, value] : defines) // (the program's, before every header: UNICODE for Unreal Engine's TCHAR)
    wrapper += "#define " + name + (value.first.empty() ? std::string() : " " + value.first) + "\n";
  for (const std::string& h : headers)
    // (intrin.h is MSVC's: another target's clang has the same SSE intrinsics in immintrin.h)
    wrapper += !options.target.windows() && h == "intrin.h" ? std::string("#include <immintrin.h>\n#include <x86intrin.h>\n") : "#include <" + h + ">\n";
  // MSVC's intrin.h declares these; clang's has them as builtins it declares itself. The code
  // generator emits each one's instruction (msvcBuiltin).
  if (std::find(headers.begin(), headers.end(), "intrin.h") != headers.end())
    wrapper += "unsigned short __popcnt16(unsigned short);\nunsigned int __popcnt(unsigned int);\nunsigned __int64 __popcnt64(unsigned __int64);\n"
               "unsigned char _rotl8(unsigned char, unsigned char);\nunsigned char _rotr8(unsigned char, unsigned char);\n"
               "unsigned short _rotl16(unsigned short, unsigned char);\nunsigned short _rotr16(unsigned short, unsigned char);\n"
               "void __debugbreak(void);\nvoid* _ReturnAddress(void);\nunsigned __int64 __rdtsc(void);\n"
               // (clang's headers outside MSVC make _xgetbv a macro of their builtin, which the import does not carry)
               "#ifdef _xgetbv\n#undef _xgetbv\nunsigned __int64 _xgetbv(unsigned int);\n#endif\n";
  // MSVC's 128-bit compare-exchange: clang's intrin.h declares it, MinGW-w64's has none (Unreal's WindowsPlatformAtomics
  // calls it).
  if (options.target.windows() && std::find(headers.begin(), headers.end(), "intrin.h") != headers.end())
    wrapper += "unsigned char _InterlockedCompareExchange128(__int64 volatile*, __int64, __int64, __int64*);\n";
  // MSVC's interlocked operations: clang's intrin.h declares some, leaving the others to its builtins (Unreal's
  // WindowsPlatformAtomics calls them all). MinGW-w64's intrin.h has them itself, some as macros.
  if (options.target.msvc() && std::find(headers.begin(), headers.end(), "intrin.h") != headers.end())
    wrapper += "char _InterlockedExchangeAdd8(char volatile*, char);\nchar _InterlockedExchange8(char volatile*, char);\n"
               "char _InterlockedAnd8(char volatile*, char);\nchar _InterlockedOr8(char volatile*, char);\n"
               "char _InterlockedXor8(char volatile*, char);\nchar _InterlockedCompareExchange8(char volatile*, char, char);\n"
               "short _InterlockedExchangeAdd16(short volatile*, short);\n"
               "short _InterlockedExchange16(short volatile*, short);\nshort _InterlockedAnd16(short volatile*, short);\n"
               "short _InterlockedOr16(short volatile*, short);\nshort _InterlockedXor16(short volatile*, short);\n"
               "short _InterlockedCompareExchange16(short volatile*, short, short);\n"
               "short _InterlockedIncrement16(short volatile*);\nshort _InterlockedDecrement16(short volatile*);\n"
               "long _InterlockedExchangeAdd(long volatile*, long);\nlong _InterlockedExchange(long volatile*, long);\n"
               "long _InterlockedAnd(long volatile*, long);\nlong _InterlockedOr(long volatile*, long);\n"
               "long _InterlockedXor(long volatile*, long);\nlong _InterlockedCompareExchange(long volatile*, long, long);\n"
               "long _InterlockedIncrement(long volatile*);\nlong _InterlockedDecrement(long volatile*);\n"
               "__int64 _InterlockedExchangeAdd64(__int64 volatile*, __int64);\n"
               "__int64 _InterlockedExchange64(__int64 volatile*, __int64);\n"
               "__int64 _InterlockedAnd64(__int64 volatile*, __int64);\n"
               "__int64 _InterlockedOr64(__int64 volatile*, __int64);\n"
               "__int64 _InterlockedXor64(__int64 volatile*, __int64);\n"
               "__int64 _InterlockedCompareExchange64(__int64 volatile*, __int64, __int64);\n"
               "__int64 _InterlockedIncrement64(__int64 volatile*);\n__int64 _InterlockedDecrement64(__int64 volatile*);\n"
               "void* _InterlockedExchangePointer(void* volatile*, void*);\n"
               "void* _InterlockedCompareExchangePointer(void* volatile*, void*, void*);\nvoid _ReadWriteBarrier(void);\n";
  // malloc.h's alloca is `#define alloca _alloca` (only where __STDC__ is not defined, as it is
  // here), which the import does not carry: declared as the function, the code generator's
  // stack allocation like _alloca.
  if (std::find(headers.begin(), headers.end(), "malloc.h") != headers.end())
    wrapper += "#undef alloca\nvoid* alloca(size_t);\n";
  // _alloca: the UCRT's malloc.h declares it, MinGW-w64's makes it a macro of __builtin_alloca, also
  // where another header includes malloc.h (MinGW-w64's stdlib.h does): declared as the function
  // wherever a header made it a macro.
  wrapper += "#ifdef _alloca\n#undef _alloca\nvoid* _alloca(size_t);\n#endif\n";
  // HRESULT_FROM_WIN32: the Windows SDK's winerror.h has it an inline function, MinGW-w64's a
  // function-like macro, which the import does not carry (its inline function only outside
  // __CRT__NO_INLINE, which clang's unoptimized -E sets with every other inline function of its
  // CRT, math.h's on __builtin_fabsf among them): declared as the function wherever a header made it
  // a macro (its definition for the link is the program's: kpp-native's inline_c.c for the game).
  wrapper += "#ifdef HRESULT_FROM_WIN32\n#undef HRESULT_FROM_WIN32\nlong HRESULT_FROM_WIN32(long);\n#endif\n";
  // GCC's builtins that C code calls (the game's Linux branches, glibc's inline functions): clang
  // declares them itself, so no header does. Declared here for the program, each unless a header
  // made it a macro (a library's `#define __builtin_expect(x, y) (x)` for MSVC); the code generator
  // emits each one's instructions (gccBuiltin).
  for (const char* declaration :
       {"int __builtin_clz(unsigned int)", "int __builtin_clzl(unsigned long)", "int __builtin_clzll(unsigned long long)",
        "int __builtin_ctz(unsigned int)", "int __builtin_ctzl(unsigned long)", "int __builtin_ctzll(unsigned long long)",
        "int __builtin_popcount(unsigned int)", "int __builtin_popcountl(unsigned long)", "int __builtin_popcountll(unsigned long long)",
        "unsigned short __builtin_bswap16(unsigned short)", "unsigned int __builtin_bswap32(unsigned int)",
        "unsigned long long __builtin_bswap64(unsigned long long)", "long __builtin_expect(long, long)",
        "void __builtin_prefetch(const void*, ...)", "void* __builtin_alloca(__SIZE_TYPE__)",
        // (aligned to its second argument's bits: Eigen's EIGEN_ALIGNED_ALLOCA under GCC and clang)
        "void* __builtin_alloca_with_align(__SIZE_TYPE__, __SIZE_TYPE__)", "void __builtin_debugtrap(void)",
        // (of any value: macOS's libkern/_OSByteOrder.h, whose OSSwapInt16 CoreFoundation's inline functions call)
        "int __builtin_constant_p(...)",
        // (the C library's functions, as SDL3's SDL_memcpy, SDL_memmove and SDL_memset call them on Linux)
        "void* __builtin_memcpy(void*, const void*, __SIZE_TYPE__)", "void* __builtin_memmove(void*, const void*, __SIZE_TYPE__)",
        "void* __builtin_memset(void*, int, __SIZE_TYPE__)",
        // (the tzcnt instruction, clang's bmiintrin.h's __tzcnt_u64 is a call of)
        "unsigned short __builtin_ia32_tzcnt_u16(unsigned short)", "unsigned int __builtin_ia32_tzcnt_u32(unsigned int)",
        "unsigned long long __builtin_ia32_tzcnt_u64(unsigned long long)",
        // (the rotates clang's ia32intrin.h's __rolb ... __rorq are calls of: MinGW-w64's intrin.h has
        // `#define _rotl64 __rolq`)
        "unsigned char __builtin_rotateleft8(unsigned char, unsigned char)", "unsigned short __builtin_rotateleft16(unsigned short, unsigned short)",
        "unsigned int __builtin_rotateleft32(unsigned int, unsigned int)",
        "unsigned long long __builtin_rotateleft64(unsigned long long, unsigned long long)",
        "unsigned char __builtin_rotateright8(unsigned char, unsigned char)",
        "unsigned short __builtin_rotateright16(unsigned short, unsigned short)",
        "unsigned int __builtin_rotateright32(unsigned int, unsigned int)",
        "unsigned long long __builtin_rotateright64(unsigned long long, unsigned long long)",
        // (Unix code of Unreal's Core: PLATFORM_RETURN_ADDRESS, its stack walk's frame, its bit scans, its debug break's trap and
        // its cycle counter on clang)
        "int __builtin_ffs(int)", "int __builtin_ffsl(long)", "int __builtin_ffsll(long long)",
        "void* __builtin_return_address(unsigned int)", "void* __builtin_frame_address(unsigned int)",
        "__attribute__((noreturn)) void __builtin_trap(void)", "unsigned long long __builtin_readcyclecounter(void)",
        // (a point the program never reaches: toml11's `#if __has_builtin(__builtin_unreachable)`; a quiet NaN of a
        // string: Blender's `#define NAN_FLT __builtin_nanf("")` under __GNUC__; clang's bit reversals, Cycles'
        // reverse_integer_bits under `#if __has_builtin(__builtin_bitreverse32)`, the 64-bit one of the target's uint64_t
        // as clang declares it)
        "__attribute__((noreturn)) void __builtin_unreachable(void)", "float __builtin_nanf(const char*)",
        "double __builtin_nan(const char*)", "unsigned char __builtin_bitreverse8(unsigned char)",
        "unsigned short __builtin_bitreverse16(unsigned short)", "unsigned int __builtin_bitreverse32(unsigned int)",
        "__UINT64_TYPE__ __builtin_bitreverse64(__UINT64_TYPE__)"})
  {
    std::string text = declaration;
    size_t start = text.find("__builtin_"), end = text.find('(', start);
    wrapper += "#ifndef " + text.substr(start, end - start) + "\n" + text + ";\n#endif\n";
  }
  // The target flags and include directories (importIncludeArgs), in the key and on clang's command
  // line, and clang's own toolchain: asked for early (ImportToolchain) or now.
  std::error_code ec;
  bool asked = early && early->take();
  std::string includeArgs = asked ? early->includeArgs : importIncludeArgs(options);
  std::string clang = asked ? early->clang : platformClangPath();
  std::string toolchain = asked ? early->toolchain : clangToolchain(clang, includeArgs);
  if (toolchain.find("clang version") == std::string::npos)
  {
    fprintf(stderr, "importing C headers failed: %s -v gave no version\n", clang.c_str());
    codegenExit = 1;
    return;
  }
  uint64_t hash = 1469598103934665603ull;
  // the version of what the cache holds (macroConstants' rules, vaListForSysV: 12 for AAPCS64's va_list; 25 for a cast to
  // a function pointer type written out, `(void (*)(int))1`; 26 for C's type of an integer literal, `0x80000000` an
  // unsigned int; 27 for glibc's assert as a conditional, withGlibcAssertsAsConditionals; 28 for a static initializer in
  // braces, FreeBSD's PTHREAD_ONCE_INIT, macroConstants' bracedInitializers; 30 for a macro of a variable's name, a
  // reference; 31 for a static initializer of lists in braces, glibc's PTHREAD_MUTEX_INITIALIZER), then what it is made from
  for (unsigned char c : "kpp import 31\n" + wrapper + includeArgs + "\n" + toolchain)
    hash = (hash ^ c) * 1099511628211ull;
  std::filesystem::path cacheDir = importCache();
  char hex[32];
  snprintf(hex, sizeof hex, "%016llx", (unsigned long long)hash);
  std::filesystem::path cached = cacheDir / (std::string(hex) + ".i");
  std::filesystem::path dependencies = cacheDir / (std::string(hex) + ".deps");
  std::string text;
  // A cached import is used only while every header clang read for it is as it was then (the
  // key names the headers imported, not what they hold: an edited kpp_directx.h is seen).
  const bool made = beside && beside->take(hex, files.size());
  bool cacheHit = made || (std::filesystem::exists(cached, ec) && headersUnchanged(dependencies));
  lastImportStamps = dependencies.string();
  if (!cacheHit)
  {
    // Several compilers may build one import at once (the spec suite's): each works in files of its
    // own and renames the results into place whole.
    std::string own = std::string(hex) + "." + std::to_string(host::processId());
    std::filesystem::path wrapperPath = cacheDir / (own + ".c");
    std::filesystem::path preprocessed = cacheDir / (own + ".pp");
    std::filesystem::path defines = cacheDir / (own + ".dm");
    std::filesystem::path makeDeps = cacheDir / (own + ".d");
    FILE* w = fopen(wrapperPath.string().c_str(), "wb");
    if (!w)
    {
      fprintf(stderr, "cannot write %s\n", wrapperPath.string().c_str());
      return;
    }
    fwrite(wrapper.data(), 1, wrapper.size(), w);
    fclose(w);
    std::string base = "\"" + clang + "\" -x c -w" + includeArgs + " \"" + wrapperPath.string() + "\"";
    int rc = host::shell(base + " -E -P -MD -MF \"" + makeDeps.string() + "\" -o \"" + preprocessed.string() + "\"");
    int rc2 = host::shell(base + " -E -dM -o \"" + defines.string() + "\"");
    if (rc != 0 || rc2 != 0)
    {
      // Which of the headers the target does not have, each named where the program imports it
      // (clang's own message names the wrapper's line in the import cache): one more preprocessing,
      // `__has_include` of each.
      std::string probe;
      for (size_t i = 0; i < headers.size(); ++i)
      {
        std::string h = !options.target.windows() && headers[i] == "intrin.h" ? std::string("immintrin.h") : headers[i];
        probe += "#if !__has_include(<" + h + ">)\nkpp_missing_header " + std::to_string(i) + "\n#endif\n";
      }
      std::filesystem::path probePath = cacheDir / (own + ".probe.c"), probed = cacheDir / (own + ".probe.pp");
      if (FILE* p = fopen(probePath.string().c_str(), "wb"))
      {
        fwrite(probe.data(), 1, probe.size(), p);
        fclose(p);
        if (host::shell(base.substr(0, base.rfind(" \"")) + " \"" + probePath.string() + "\" -E -P -o \"" + probed.string() + "\"") == 0)
        {
          std::string out = readWholeFile(probed);
          for (size_t at = out.find("kpp_missing_header "); at != std::string::npos; at = out.find("kpp_missing_header ", at + 1))
          {
            size_t i = size_t(strtoul(out.c_str() + at + 19, nullptr, 10));
            if (i < headers.size())
              fprintf(stderr, "%s: error: the C header %s is not found for %s: %s has it\n",
                      placeOf(importedAt[i].first, importedAt[i].second).c_str(), headers[i].c_str(), options.target.name.c_str(),
                      options.target.windows() ? "no include directory" : "neither the sysroot nor an include directory");
          }
        }
        std::filesystem::remove(probePath, ec);
        std::filesystem::remove(probed, ec);
      }
      fprintf(stderr, "importing C headers failed (clang exit %d/%d)\n", rc, rc2);
      codegenExit = 1;
      return;
    }
    std::string definesText = readWholeFile(defines);
    std::map<std::string, std::string> expansions = expandMacroCalls(definesText, wrapper, cacheDir / (own + ".x.c"), clang, includeArgs);
    text = withGlibcAssertsAsConditionals(readWholeFile(preprocessed));
    std::set<std::string> renamedFunctions;
    std::string macroTypes = renameNamesBeforeTheirMacros(text, definesText, options.target.mac() ? "_" : "", renamedFunctions);
    text += macroTypes;
    std::set<std::string> functions, variables, typedefs = typedefNames(text);
    std::set<std::string> values = valueNames(text, &functions, &variables);
    text += macroConstants(definesText, expansions, typedefs, values, tagNames(text), renamedFunctions, variables);
    if (options.target.windows())
      text += windowsSetjmpMacros(definesText, functions, typedefs);
    std::string packProblem = applyPragmaPack(text);
    if (!packProblem.empty())
    {
      fprintf(stderr, "error: importing C headers: %s\n", packProblem.c_str());
      codegenExit = 1;
      return;
    }
    if (!options.target.windows() && !(options.target.mac() && options.target.arm64())) // (Apple's arm64: a char*, as Windows')
      text = vaListForSysV(text, options.target.arm64());
    // The import, then its stamps (a reader that finds the import with older stamps checks those:
    // they still match only when the headers, and so the import, are the same).
    std::filesystem::path ownImport = cacheDir / (own + ".i"), ownStamps = cacheDir / (own + ".deps");
    if (FILE* out = fopen(ownImport.string().c_str(), "wb"))
    {
      fwrite(text.data(), 1, text.size(), out);
      fclose(out);
      std::filesystem::rename(ownImport, cached, ec);
      if (!ec && writeHeaderStamps(readWholeFile(makeDeps), wrapperPath, ownStamps))
        std::filesystem::rename(ownStamps, dependencies, ec);
    }
    for (const std::filesystem::path& p : {wrapperPath, preprocessed, defines, makeDeps, ownImport, ownStamps, cacheDir / (own + ".x.c"), cacheDir / (own + ".x.pp")})
      std::filesystem::remove(p, ec);
  }
  else if (!made)
    text = readWholeFile(cached);
  // The imported declarations become one more file, parsed in C mode.
  if (made)
  {
    files.push_back(std::move(beside->source));
    lexed.push_back(std::move(beside->lexed));
    parsed.push_back(std::move(beside->parsed));
  }
  else
  {
    SourceFile source;
    source.path = "<imported C headers>";
    source.text = std::move(text);
    source.text.reserve(source.text.size() + 1);
    files.push_back(std::move(source));
    lexed.emplace_back();
    parsed.push_back(parseImport(files.back(), lexed.back(), symbols, files.size() - 1, tag, options.threads));
  }
  if (beside)
    beside->note(hex);
  for (size_t i = 0; i < parsed.size(); ++i)
  {
    // The vectors may have grown: re-point the parsed files at their tokens and text.
    parsed[i]->tokens = &lexed[i].tokens;
    parsed[i]->text = files[i].text;
  }
  std::vector<std::string> libraryNames;
  size_t leftOut = leaveOutLibraryFunctions(parsed, *parsed.back(), symbols, libraryNames);
  std::string leftOutText;
  if (leftOut)
  {
    leftOutText = ", " + std::to_string(leftOut) + " left out as the standard library's (";
    for (size_t i = 0; i < libraryNames.size(); ++i)
      leftOutText += (i ? ", " : "") + libraryNames[i];
    leftOutText += ")";
  }
  char line[1024];
  snprintf(line, sizeof line, "imports: %zu header(s) -> %zu declarations, %zu parse errors (ignored)%s, %.3f s%s\n", headers.size(),
           size_t(parsed.back()->declCount), parsed.back()->diagnostics.size(), leftOutText.c_str(),
           seconds(std::chrono::steady_clock::now() - importStart), made ? " (cached, parsed beside the program)" : cacheHit ? " (cached)" : "");
  lastImportsLine = line; // a compile server's incremental build prints it again (Build::importsLine)
  report("%s", line);
}
}
