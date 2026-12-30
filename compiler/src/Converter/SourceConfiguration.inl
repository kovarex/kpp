// SourceConfiguration.inl: the configured sources: include directories, blanking, SourceConfiguration::Impl.
// Part of convert.cpp, included where it stood (a file of its own since 2026-11-05, moved without a change).

// A C library's include directories (its overrides' includes.txt, directories below its root, as
// build.kpp's include() gives them: zstd's common\), where its files' includes are found too
// (`#include "mem.h"` in compress\zstd_compress.c). Its root: each root of the conversion that is a directory,
// and the library's directory of each (the directory below `libraries` that holds it), a file too: a config whose
// sources.txt names files (SDL3's, the files of each platform's build) gives no directory, and includes.txt's
// `..\kpp-native\include\sdl-linux` and `include` are below libraries\SDL3.
static std::vector<std::filesystem::path> cIncludeDirectories(const std::filesystem::path& overridesDir,
                                                              const std::vector<std::filesystem::path>& roots)
{
  std::vector<std::filesystem::path> out;
  if (overridesDir.empty())
    return out;
  std::string list;
  if (FILE* f = fopen((overridesDir / "includes.txt").string().c_str(), "rb"))
  {
    char buffer[4096];
    size_t n;
    while ((n = fread(buffer, 1, sizeof buffer, f)) > 0)
      list.append(buffer, n);
    fclose(f);
  }
  std::error_code ec;
  std::vector<std::filesystem::path> bases;
  auto base = [&](const std::filesystem::path& directory)
  {
    if (std::find(bases.begin(), bases.end(), directory) == bases.end())
      bases.push_back(directory);
  };
  for (const auto& root : roots)
  {
    std::filesystem::path normal = std::filesystem::absolute(root, ec).lexically_normal();
    if (std::filesystem::is_directory(root, ec))
      base(root);
    for (std::filesystem::path at = normal; at.has_parent_path() && at.parent_path() != at; at = at.parent_path())
      if (at.parent_path().filename() == "libraries")
      {
        if (std::filesystem::is_directory(at, ec))
          base(at);
        break;
      }
  }
  for (size_t pos = 0; pos < list.size();)
  {
    size_t end = list.find('\n', pos);
    if (end == std::string::npos)
      end = list.size();
    std::string line = list.substr(pos, end - pos);
    pos = end + 1;
    size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
    if (a == std::string::npos || line[a] == '#')
      continue;
    for (const auto& directory : bases)
      out.push_back((directory / line.substr(a, b - a + 1)).lexically_normal());
  }
  return out;
}

// A path as a key: absolute, normalised, lower case (Windows paths ignore case).
static std::string pathKeyOf(const std::filesystem::path& p)
{
  std::error_code ec;
  std::string s = std::filesystem::absolute(p, ec).lexically_normal().generic_string();
  for (char& c : s)
    c = (char)tolower((unsigned char)c);
  return s;
}

// The parameters and the body of a function-like macro's entry in a macro table (functionMacroEntry).
static std::optional<std::pair<std::vector<std::string>, std::string>> functionMacroOfEntry(const std::string& entry)
{
  const size_t mark = isFunctionMacroEntry(entry) ? entry.find(functionMacroMark, 1) : std::string::npos;
  if (mark == std::string::npos)
    return std::nullopt;
  std::vector<std::string> params;
  std::string list = entry.substr(1, mark - 1);
  for (size_t start = 0; start <= list.size();)
  {
    size_t comma = std::min(list.find(',', start), list.size());
    size_t a = list.find_first_not_of(" \t", start), b = list.find_last_not_of(" \t", comma == 0 ? 0 : comma - 1);
    if (a != std::string::npos && a < comma && b != std::string::npos && b >= a)
      params.push_back(list.substr(a, b + 1 - a));
    start = comma + 1;
  }
  std::string body = entry.substr(mark + 1);
  standardVariadicParameter(params, body);
  return std::make_pair(std::move(params), std::move(body));
}

// The system headers' function-like macros a C file reaches (those of its `defined` that a system header gave), as the
// conversion writes them out where the code calls them, C expanding them there (OpenSSL's BIO_reset(b), `(int)BIO_ctrl(b,
// BIO_CTRL_RESET,0,NULL)`; glibc's FD_SET, its fd_set's bits): not those whose header declares a function of the name
// too, whose call is the function's (`functions`: C11 7.1.4, glibc's isupper), nor those kpp has itself, which the
// conversion writes as it does without system headers (assert, va_start, offsetof, alloca, the math classification; the
// SSE operations clang's intrinsics headers have as macros, _mm_shuffle_ps and _MM_SHUFFLE, which kpp's code generator
// builds: sse_macros.hpp). system-macros.py leaves the same ones as the build has them.
// In a body, an object-like system macro is written out too, as C expands it there, but for a plain constant (a number,
// or another name for one: BIO_CTRL_RESET, which the C import declares) and one the conversion writes by name (NULL,
// errno): glibc's __FD_ELT(d) is `((d) / (8 * (int) sizeof (__fd_mask)))`, its __NFDBITS written out. A string literal
// is written out, as the conversion writes a system header's string macro at the library's own uses (cSystemStrings).
static SystemMacros systemFunctionMacros(const Preprocessed& p, const std::set<std::string>& functions)
{
  static const std::set<std::string> kppOwn = {"assert", "va_start", "va_end", "va_arg", "va_copy", "__va_copy", "offsetof", "alloca",
                                               "fpclassify", "signbit", "isnan", "isinf", "isfinite", "isnormal"};
  auto objectBody = [&](const std::string& name) -> const std::string*
  {
    auto entry = p.defined.find(name);
    return entry != p.defined.end() && !isFunctionMacroEntry(entry->second) && p.systemDefined.count(name) ? &entry->second : nullptr;
  };
  // (a number, or a name of one: what the C import declares a constant of as it is)
  std::function<bool(const std::string&, int)> plain = [&](const std::string& body, int depth)
  {
    size_t a = body.find_first_not_of(" \t"), b = body.find_last_not_of(" \t");
    if (a == std::string::npos)
      return false;
    std::string text = body.substr(a, b + 1 - a);
    while (text.size() > 2 && text.front() == '(' && text.back() == ')')
      text = text.substr(1, text.size() - 2);
    if (!text.empty() && (text[0] == '-' || text[0] == '+'))
      text.erase(0, 1);
    if (!text.empty() && (isdigit((unsigned char)text[0]) || (text[0] == '.' && text.size() > 1 && isdigit((unsigned char)text[1]))))
      return text.find_first_not_of("0123456789abcdefABCDEFxX.+-uUlLpP") == std::string::npos;
    if (text.empty() || !(isalpha((unsigned char)text[0]) || text[0] == '_') ||
        std::find_if(text.begin(), text.end(), [](char c) { return !isIdentChar(c); }) != text.end())
      return false;
    const std::string* inner = depth < 16 ? objectBody(text) : nullptr;
    return inner && *inner != text && plain(*inner, depth + 1);
  };
  // The body with the object-like system macros in it written out (not a parameter, nor a name `#` or `##` takes)
  std::function<std::string(const std::string&, const std::vector<std::string>&, std::set<std::string>&)> writtenOut =
    [&](const std::string& body, const std::vector<std::string>& params, std::set<std::string>& active)
  {
    std::string out;
    for (size_t i = 0; i < body.size();)
    {
      if (size_t end = quotedEnd(body, i); end != std::string::npos)
      {
        out.append(body, i, end - i);
        i = end;
        continue;
      }
      if (!(isalpha((unsigned char)body[i]) || body[i] == '_') || (i > 0 && isIdentChar(body[i - 1])))
      {
        out += body[i++];
        continue;
      }
      size_t end = i;
      while (end < body.size() && isIdentChar(body[end]))
        ++end;
      std::string name = body.substr(i, end - i);
      size_t before = body.find_last_not_of(" \t", i == 0 ? std::string::npos : i - 1), after = body.find_first_not_of(" \t", end);
      bool operand = (before != std::string::npos && body[before] == '#') || (after != std::string::npos && body.compare(after, 2, "##") == 0);
      const std::string* object = operand || active.count(name) || std::find(params.begin(), params.end(), name) != params.end() ||
                                      knownMacros.count(name)
                                    ? nullptr
                                    : objectBody(name);
      if (object && *object != name && !plain(*object, 0))
      {
        active.insert(name);
        out += writtenOut(*object, {}, active);
        active.erase(name);
      }
      else
        out += name;
      i = end;
    }
    return out;
  };
  SystemMacros out;
  for (const std::string& name : p.systemDefined)
  {
    auto entry = p.defined.find(name);
    if (entry == p.defined.end() || functions.count(name) || kppOwn.count(name) || name.rfind("_mm_", 0) == 0 ||
        name.rfind("_MM_", 0) == 0)
      continue;
    if (auto macro = functionMacroOfEntry(entry->second))
    {
      std::set<std::string> active = {name};
      out[name] = {macro->first, writtenOut(macro->second, macro->first, active)};
    }
  }
  return out;
}

// The system headers' object-like macros of type words and qualifiers a C file reaches (those of its `defined` that a
// system header gave, as systemFunctionMacros has the function-like ones): X11's Xlib.h `#define Bool int` and `#define
// Status int`, its Xfuncproto.h `#define _Xconst const`, which SDL3's X11 code writes in its declarations (`static Bool
// isMapNotify(...)`, `Status status = 0;`, `_Xconst char *name`). Written out where the code names them, as C expands them
// there (blankForParse, and in the file's macros' expansions): kpp's C import declares nothing of such a name that the
// converted code could name (Bool is a variable there, "'Bool' is a variable, not a type", and _Xconst nothing). Not C's
// bool, true and false (stdbool.h's), which the conversion writes as kpp's. By name: the words, a space apart.
using SystemTypes = std::map<std::string, std::string>;
static SystemTypes systemTypeMacros(const Preprocessed& p)
{
  static const std::set<std::string> words = {"const", "volatile", "void", "char", "short", "int", "long", "float", "double",
                                              "signed", "unsigned"};
  SystemTypes out;
  for (const std::string& name : p.systemDefined)
  {
    auto entry = p.defined.find(name);
    if (entry == p.defined.end() || isFunctionMacroEntry(entry->second) || name == "bool" || name == "true" || name == "false")
      continue;
    const std::string& body = entry->second;
    std::string written;
    bool typed = true;
    for (size_t a = body.find_first_not_of(" \t"); typed && a != std::string::npos; a = body.find_first_not_of(" \t", a))
    {
      size_t e = std::min(body.find_first_of(" \t", a), body.size());
      typed = words.count(body.substr(a, e - a)) != 0;
      written += (written.empty() ? "" : " ") + body.substr(a, e - a);
      a = e;
    }
    if (typed && !written.empty())
      out[name] = written;
  }
  return out;
}

// The functions the system headers' `declare` lines declare (SystemHeaders::declarations, `TYPE NAME(...)` each, as
// system-macros.py writes them: those the library's code and the macros the conversion writes out call), by name.
static std::set<std::string> systemFunctionNames(const std::vector<std::string>& declarations)
{
  std::set<std::string> out;
  for (const std::string& declaration : declarations)
  {
    size_t end = declaration.find('(');
    while (end != std::string::npos && end > 0 && (declaration[end - 1] == ' ' || declaration[end - 1] == '\t'))
      --end;
    size_t begin = end == std::string::npos ? 0 : end;
    while (begin > 0 && isIdentChar(declaration[begin - 1]))
      --begin;
    if (end != std::string::npos && begin < end)
      out.insert(declaration.substr(begin, end - begin));
  }
  return out;
}

// The system headers' object-like macros a C file reaches whose bodies kpp's C import declares no constant of: a call
// of a function the import declares (`declared`, systemFunctionNames: glibc's signal.h `#define SIGRTMIN
// (__libc_current_sigrtmin ())`, from which SDL3's evdev keyboard code counts its signals; not a function-like macro,
// linux/hidraw.h's `#define HIDIOCGRDESCSIZE _IOR('H', 0x01, int)`, which the import makes a constant of, nor a compiler's
// builtin, glibc's `#define INFINITY (__builtin_inff ())`, the clib's INFINITY) or a member's path (linux/input.h's
// `#define input_event_sec time.tv_sec`, which SDL3's evdev code reads as `event->input_event_sec`; glibc's st_mtime and
// si_pid). Written out where the code names them, after `.` and `->` too, as C expands them there (convertToKpp's
// objectMacros): the import has no constant of a call, whose value C takes at each use, and a member's path is no name.
// Not one the conversion spells itself (knownMacros: errno), nor C's streams, which kpp's clib declares on every
// platform (the UCRT's `#define stdout (__acrt_iob_func(1))`). system-macros.py's expression_macro has the same rule. By
// name: the body.
static SystemTypes systemExpressionMacros(const Preprocessed& p, const std::set<std::string>& declared)
{
  static const std::set<std::string> streams = {"stdin", "stdout", "stderr"};
  SystemTypes out;
  for (const std::string& name : p.systemDefined)
  {
    auto entry = p.defined.find(name);
    if (entry == p.defined.end() || isFunctionMacroEntry(entry->second) || knownMacros.count(name) || streams.count(name))
      continue;
    // the body's tokens, roughly: names, numbers, literals and punctuators (`->` one)
    const std::string& body = entry->second;
    std::vector<std::string> tokens;
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      size_t end = i + 1;
      if (c == ' ' || c == '\t')
      {
        ++i;
        continue;
      }
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
        end = literal;
      else if (isIdentChar(c) || (c == '.' && i + 1 < body.size() && isdigit((unsigned char)body[i + 1])))
        while (end < body.size() && (isIdentChar(body[end]) || (isdigit((unsigned char)c) && body[end] == '.')))
          ++end;
      else if (c == '-' && i + 1 < body.size() && body[i + 1] == '>')
        end = i + 2;
      tokens.push_back(body.substr(i, end - i));
      i = end;
    }
    auto name_ = [](const std::string& t) { return !t.empty() && (isalpha((unsigned char)t[0]) || t[0] == '_'); };
    bool expression = false;
    for (size_t k = 0; k + 1 < tokens.size() && !expression; ++k)
    {
      bool call = tokens[k + 1] == "(" && declared.count(tokens[k]);
      bool member = (tokens[k] == "." || tokens[k] == "->") && k > 0 && name_(tokens[k + 1]) &&
                    (name_(tokens[k - 1]) || tokens[k - 1] == ")" || tokens[k - 1] == "]");
      expression = call || member;
    }
    if (expression)
      out[name] = body;
  }
  return out;
}

// The system headers' object-like macros a C file reaches, by name: each one's body. C expands one in an argument of a
// macro before it puts the argument in, where the macro passes it on to one that stringizes or pastes it (C11 6.10.3.1),
// which the conversion's expansion does too (preExpandedSpelling): SDL3's `SDL_assert_release(viewport != NULL)`, which
// SDL_enabled_assert stringizes, reports "viewport != ((void*)0)".
static SystemTypes systemObjectMacros(const Preprocessed& p)
{
  SystemTypes out;
  for (const std::string& name : p.systemDefined)
    if (auto entry = p.defined.find(name); entry != p.defined.end() && !isFunctionMacroEntry(entry->second))
      out[name] = entry->second;
  return out;
}

// A call of a system function-like macro (systemFunctionMacros) as C expands it: the arguments put in for the parameters
// (their spellings where `#` stringizes or `##` pastes them, else expanded first), `##` pasting, then the result
// rescanned for the others (not this one, nor one it is inside of).
static std::string expandSystemMacroCall(const SystemMacros& macros, const std::string& name, const std::vector<std::string>& args,
                                         std::set<std::string>& active);

// The system function-like macros' calls in a text written out as C expands them.
static std::string expandSystemMacroCalls(const SystemMacros& macros, const std::string& text, std::set<std::string>& active)
{
  std::string out;
  for (size_t i = 0; i < text.size();)
  {
    if (size_t end = commentEnd(text, i); end != std::string::npos)
    {
      out.append(text, i, end - i); // (an argument's comment as written: no calls, no literals)
      i = end;
      continue;
    }
    if (size_t end = quotedEnd(text, i); end != std::string::npos)
    {
      out.append(text, i, end - i);
      i = end;
      continue;
    }
    if (!(isalpha((unsigned char)text[i]) || text[i] == '_') || (i > 0 && isIdentChar(text[i - 1])))
    {
      out += text[i++];
      continue;
    }
    size_t end = i;
    while (end < text.size() && isIdentChar(text[end]))
      ++end;
    std::string name = text.substr(i, end - i);
    size_t open = text.find_first_not_of(" \t\r\n", end);
    if (active.count(name) || !macros.count(name) || open == std::string::npos || text[open] != '(')
    {
      out += name;
      i = end;
      continue;
    }
    std::vector<std::string> args;
    int depth = 0;
    size_t from = open + 1, close = std::string::npos;
    for (size_t k = open; k < text.size() && close == std::string::npos; ++k)
    {
      char c = text[k];
      if (size_t end = commentEnd(text, k); end != std::string::npos)
      {
        k = end - 1; // (a comment: no commas, no literals)
        continue;
      }
      if (size_t literal = quotedEnd(text, k); literal != std::string::npos)
      {
        k = literal - 1;
        continue;
      }
      if (c == '(' || c == '[' || c == '{')
        ++depth;
      else if (c == ')' || c == ']' || c == '}')
      {
        if (--depth == 0)
        {
          args.push_back(text.substr(from, k - from));
          close = k;
        }
      }
      else if (c == ',' && depth == 1)
      {
        args.push_back(text.substr(from, k - from));
        from = k + 1;
      }
    }
    if (close == std::string::npos)
    {
      out += name;
      i = end;
      continue;
    }
    for (std::string& a : args)
    {
      size_t f = a.find_first_not_of(" \t\r\n"), l = a.find_last_not_of(" \t\r\n");
      a = f == std::string::npos ? std::string() : a.substr(f, l + 1 - f);
    }
    if (args.size() == 1 && args[0].empty() && macros.at(name).first.empty())
      args.clear();
    out += expandSystemMacroCall(macros, name, args, active);
    i = close + 1;
  }
  return out;
}

static std::string expandSystemMacroCall(const SystemMacros& macros, const std::string& name, const std::vector<std::string>& args,
                                         std::set<std::string>& active)
{
  const auto& [params, body] = macros.at(name);
  bool variadic = !params.empty() && params.back() == "...";
  auto argumentOf = [&](const std::string& word, bool spelled) -> std::optional<std::string>
  {
    std::string value;
    if (variadic && word == "__VA_ARGS__")
      for (size_t k = params.size() - 1; k < args.size(); ++k)
        value += (k + 1 == params.size() ? "" : ",") + args[k];
    else if (size_t k = size_t(std::find(params.begin(), params.end(), word) - params.begin()); k < params.size() && word != "...")
      value = k < args.size() ? args[k] : std::string();
    else
      return std::nullopt;
    return spelled ? value : expandSystemMacroCalls(macros, value, active);
  };
  std::string out;
  for (size_t i = 0; i < body.size();)
  {
    if (size_t end = quotedEnd(body, i); end != std::string::npos)
    {
      out.append(body, i, end - i);
      i = end;
      continue;
    }
    bool stringized = body[i] == '#' && body.compare(i, 2, "##") != 0 && (i == 0 || body[i - 1] != '#');
    size_t at = stringized ? body.find_first_not_of(" \t", i + 1) : i;
    if (at == std::string::npos || !(isalpha((unsigned char)body[at]) || body[at] == '_') || (at > 0 && isIdentChar(body[at - 1]) && !stringized))
    {
      out += body[i++];
      continue;
    }
    size_t end = at;
    while (end < body.size() && isIdentChar(body[end]))
      ++end;
    std::string word = body.substr(at, end - at);
    size_t before = out.find_last_not_of(" \t"), after = body.find_first_not_of(" \t", end);
    bool pasted = (before != std::string::npos && before > 0 && out.compare(before - 1, 2, "##") == 0) ||
                  (after != std::string::npos && body.compare(after, 2, "##") == 0);
    std::optional<std::string> argument = argumentOf(word, stringized || pasted);
    if (stringized && argument)
      out += stringize(*argument);
    else
      out += stringized ? body.substr(i, end - i) : argument ? *argument : word;
    i = end;
  }
  // `##`: the two sides joined
  for (size_t paste; (paste = out.find("##")) != std::string::npos;)
  {
    size_t a = paste, b = paste + 2;
    while (a > 0 && (out[a - 1] == ' ' || out[a - 1] == '\t'))
      --a;
    while (b < out.size() && (out[b] == ' ' || out[b] == '\t'))
      ++b;
    out.erase(a, b - a);
  }
  active.insert(name);
  std::string expanded = expandSystemMacroCalls(macros, out, active);
  active.erase(name);
  return expanded;
}

namespace
{
  // Windows' macros of nothing: its functions' calling conventions, and the pointers of its 16-bit days.
  const std::set<std::string, std::less<>> windowsMacrosOfNothing = {"NTAPI",            "WINAPI", "APIENTRY", "CALLBACK",
                                                                     "STDMETHODCALLTYPE", "FAR",    "NEAR"};

  // Where a name stands in a file's code: the offset of the last character of the code before it (npos: none), where the
  // declaration or statement that it is in begins, and the bracket that is open around it.
  struct CodePlace
  {
    size_t before = std::string::npos, statement = 0;
    std::vector<char> open;
    // The next character of the code, c at offset i.
    void add(size_t i, char c)
    {
      before = i;
      if (c == '(' || c == '[' || c == '{')
        open.push_back(c);
      else if ((c == ')' || c == ']' || c == '}') && !open.empty())
        open.pop_back();
      if (c == ';' || c == '{' || c == '}')
        statement = i + 1;
    }
  };

  // Whether such a macro can be what ends at offset `to` of a file's code t, from the code around it: one stands in a
  // declaration's type (`LRESULT CALLBACK WndProc(`, `int FAR* p`, `(WINAPI *Fn)(HWND)`, `std::function<BOOL
  // CALLBACK(HWND)>`). An operand, a declared or a qualified name (`x < NEAR`, `enum { NEAR, FAR }`, `float NEAR = 0.1f;`,
  // `Range::NEAR`, `NEAR(x)`) is none.
  bool macroOfNothingPlace(const std::string& t, const CodePlace& place, size_t to)
  {
    auto codeAfter = [&](size_t i)
    {
      while (i < t.size())
        if (size_t comment = commentEnd(t, i); comment != std::string::npos)
          i = comment;
        else if (isspace((unsigned char)t[i]) || t[i] == '\\')
          ++i;
        else
          break;
      return i;
    };
    auto at = [&](size_t i) { return i < t.size() ? t[i] : '\0'; };
    const size_t next = codeAfter(to);
    const char c = at(next), second = at(next + 1);
    // the character before it, and the word that it ends
    const size_t before = place.before;
    const char last = at(before), lastButOne = before == 0 ? '\0' : at(before - 1);
    size_t wordAt = before == std::string::npos ? 0 : before + 1;
    while (wordAt > 0 && isIdentChar(t[wordAt - 1]))
      --wordAt;
    const std::string word = before == std::string::npos ? std::string() : t.substr(wordAt, before + 1 - wordAt);
    if (last == '.' || (last == ':' && lastButOne == ':') || (last == '>' && lastButOne == '-'))
      return false; // (a member, a qualified name)
    // (after a function's parameters: `[](HWND) CALLBACK -> BOOL {`, `HRESULT f() const STDMETHODCALLTYPE = 0;`)
    static const std::set<std::string, std::less<>> afterParameters = {"const",    "volatile", "noexcept",
                                                                       "override", "final",    "mutable"};
    size_t head = wordAt;
    while (head > 0 && isspace((unsigned char)t[head - 1]))
      --head;
    const bool parameters = last == ')' || (afterParameters.count(word) && head > 0 && t[head - 1] == ')');
    // (where only an operand can follow; `*`, `&` and `>` end a type too)
    static const std::set<std::string, std::less<>> beforeOperand = {
      "return", "case", "throw", "co_return", "co_yield", "co_await", "new", "delete", "sizeof", "else", "do", "not"};
    const bool operand =
      beforeOperand.count(word) || (last && strchr("=+-/%<!~|^?,:", last)) || (last == '&' && lastButOne == '&');
    switch (c)
    {
      case ',':
      case ')':
        // (in parentheses, whole, it may be what a macro is given: `DLL_FUNCTION(BOOL, WINAPI, GetX)`; a parameter's name
        // follows its type, an enumerator stands in braces)
        return !place.open.empty() && place.open.back() == '(' && (last == '(' || last == ',');
      case '}': case ']': case '.': case '+': case '/': case '%': case '<': case '>': case '!': case '?': case '|': case '^':
        return false;
      case '[':
        return second == '[';
      case '=':
        return parameters && second != '=';
      case '-':
        return parameters && second == '>';
      case ':':
        return second == ':' ? next != to : parameters; // (`void WINAPI ::Start()`; `NEAR::value`)
      case '&':
        return second != '&' && !operand;
      case '*':
        return !operand;
      case ';':
        return parameters || (!isIdentChar(last) && !operand && !(last && strchr("*&>(", last)));
      case '{':
      {
        // (`Range NEAR{0, 1};` declares it, `[](HWND) -> BOOL CALLBACK {` does not)
        static const std::set<std::string, std::less<>> declares = {"struct", "class", "union", "enum", "namespace"};
        if (operand || last == '(' || declares.count(word))
          return false;
        return word.empty() || parameters ||
               t.substr(place.statement, before + 1 - place.statement).find("->") != std::string::npos;
      }
      case '(':
      {
        // A call or an object made, `NEAR(x)`; a function's own name, `float NEAR(float x);`, where the declaration has only a
        // type before it. Not a pointer's declarator, `BOOL CALLBACK (*fn)(HWND)`, nor a function's in parentheses, `int
        // WINAPI (WinMain)(...)`, nor a function's type, `using Fn = BOOL CALLBACK(HWND)`.
        const char inside = at(codeAfter(next + 1));
        if (inside == '*' || inside == '&' || inside == '^')
          return true;
        if (operand || !last || strchr(";{}(", last))
          return false;
        size_t close = closingParenthesis(t, next);
        if (close == std::string::npos || at(codeAfter(close + 1)) == '(')
          return true;
        int angles = 0;
        for (size_t i = place.statement; i <= before;)
          if (size_t skipped = commentEnd(t, i); skipped != std::string::npos || (skipped = quotedEnd(t, i)) != std::string::npos)
            i = skipped;
          else if (t[i] == '=' || t[i] == '(')
            return true;
          else
            angles += t[i] == '<' ? 1 : t[i] == '>' ? -1 : 0, ++i;
        return angles > 0;
      }
      default:
        return true;
    }
  }
}

// Takes out of a file's configured text, for the parse, what is no C++ to the parser and what the
// conversion writes differently, recording each in `blanked` with its replacement (offsets stay):
// the empty macros the converter drops (BEGIN_SUPPRESS_CONVERSIONS before a definition, FAR in a
// cast; one used as a call with its arguments, FORMAT_ATTR(4, 5)), FORMAT_STRING( and its `)`
// around a parameter, a C library's system macro that is a type where it is called (systemMacros: OpenSSL's
// `STACK_OF(X509) *ca`, `struct stack_st_X509 *ca`, its tag for the parse), one of type words and qualifiers
// (systemTypes: X11's `_Xconst char *name`, `const char *name`), and
// MSVC's structured exception handling, `__try` (try) and `__except (filter)` (catch (...)), which
// the parse reads as two blocks. Comments, literals and preprocessor lines are left alone, and so are the macros of the
// file's own that have the names of the converter's (ownMacros); Windows' of nothing and FORMAT_STRING( wait in
// Preprocessed::hiddenNames until every file is read.
static void blankForParse(Preprocessed& p, const std::set<std::string>& ownMacros, const CMacros* cMacros = nullptr,
                          const SystemMacros* systemMacros = nullptr, const SystemTypes* systemTypes = nullptr)
{
  std::string& t = p.configured;
  auto blank = [&](size_t from, size_t to, std::string replacement)
  {
    for (size_t k = from; k < to; ++k)
      if (t[k] != '\n' && t[k] != '\r')
        t[k] = ' ';
    p.blanked.push_back({uint32_t(from), uint32_t(to - from), std::move(replacement)});
  };
  // The `)` that closes the `(` at open, or npos (past comments: a quote in one, `__except(/* it's */ 1)`, opens no
  // literal, which ran on to a `)` far after, all of it blanked).
  auto closing = [&](size_t open) { return closingParenthesis(t, open); };
  // C: a use of a macro whose expansion declares (CMacros::declaration), written as the preprocessor writes it, for the
  // parse and the conversion: libpng's `PNG_FUNCTION(void, PNGAPI png_error, (args), PNG_NORETURN)` is `void PNGAPI
  // png_error (args)`, `PNG_INTERNAL_FUNCTION(png_voidp, png_malloc_base, (args), PNG_ALLOCATED)` `extern png_voidp
  // png_malloc_base (args)` and `PNG_CALLBACK(void, *png_error_ptr, (args))` `void (*png_error_ptr) (args)`: the
  // arguments it keeps stay where they are, the separators between them become the expansion's parentheses, and the
  // name the storage words (which fit where they stand). Not where an argument the expansion puts before the others is
  // more than attributes (CMacros::attributeOnly), whose loss is all the parse's reading takes, or the words do not fit.
  // A noreturn among them (CMacros::noreturn, `__attribute__((noreturn))`) is written first, kpp's [[noreturn]]: libpng's
  // png_error and png_default_error.
  // The conversion writes the use once the edits inside its arguments are known (Preprocessed::declarationUses), so that
  // what it inserts at an argument's end (a tag renamed, cRenameTags) is the argument's, not cancelled by the separator.
  auto declarationSeen = [&](size_t i, size_t open, const CMacros::Declaration& d)
  {
    size_t close = closing(open);
    if (close == std::string::npos)
      return false;
    std::vector<std::pair<size_t, size_t>> args;
    size_t from = open + 1;
    int depth = 0;
    for (size_t k = open + 1; k <= close; ++k)
    {
      char ch = t[k];
      if (size_t end = commentEnd(t, k); end != std::string::npos && end <= close)
      {
        k = end - 1; // (a comment: no commas, no literals)
        continue;
      }
      if (size_t literal = quotedEnd(t, k); literal != std::string::npos)
      {
        k = literal - 1;
        continue;
      }
      if (ch == '(')
        ++depth;
      else if (ch == ')' && depth > 0)
        --depth;
      else if ((ch == ',' && depth == 0) || k == close)
      {
        args.push_back({from, k});
        from = k + 1;
      }
    }
    bool noreturn = false;
    for (size_t a : d.attributes)
    {
      if (a >= args.size())
        return false;
      // (its words, outside comments: attribute macros, or `__attribute__((...))` and `__declspec(...)` themselves)
      for (size_t k = args[a].first; k < args[a].second;)
      {
        if (t.compare(k, 2, "/*") == 0)
        {
          size_t e = t.find("*/", k + 2);
          k = e == std::string::npos || e + 2 > args[a].second ? args[a].second : e + 2;
          continue;
        }
        if (!isIdentChar(t[k]))
        {
          if (!isspace((unsigned char)t[k]))
            return false;
          ++k;
          continue;
        }
        size_t e = k;
        while (e < args[a].second && isIdentChar(t[e]))
          ++e;
        std::string word = t.substr(k, e - k);
        if ((word == "__attribute__" || word == "__declspec") && t.find_first_not_of(" \t", e) < args[a].second &&
            t[t.find_first_not_of(" \t", e)] == '(')
        {
          size_t c = closing(t.find_first_not_of(" \t", e));
          if (c == std::string::npos || c >= args[a].second || !attributesOnly(t.substr(k, c + 1 - k), &noreturn))
            return false; // (one that lays something out is kept, not dropped with the rest: CMacros::attributeOnly)
          k = c + 1;
          continue;
        }
        if (!cMacros->attributeOnly.count(word))
          return false;
        noreturn = noreturn || cMacros->noreturn.count(word);
        k = e;
      }
    }
    for (const auto& [a, parenthesized] : d.kept)
      if (a >= args.size())
        return false;
    // the separators: before the first argument kept (with the storage words), between two, after the last; in the
    // parse's text a parenthesis that closes at a separator's start and one that opens at its end
    std::vector<std::pair<size_t, size_t>> gaps;
    std::vector<std::string> written, parse;
    for (size_t k = 0; k <= d.kept.size(); ++k)
    {
      size_t gapFrom = k == 0 ? i : args[d.kept[k - 1].first].second;
      size_t gapTo = k == d.kept.size() ? close + 1 : args[d.kept[k].first].first;
      // (and the spaces around a separator, the arguments' own)
      while (k > 0 && gapFrom > args[d.kept[k - 1].first].first && (t[gapFrom - 1] == ' ' || t[gapFrom - 1] == '\t'))
        --gapFrom;
      while (k < d.kept.size() && gapTo < args[d.kept[k].first].second && (t[gapTo] == ' ' || t[gapTo] == '\t'))
        ++gapTo;
      bool closes = k > 0 && d.kept[k - 1].second, opens = k < d.kept.size() && d.kept[k].second;
      std::string words = k == 0 ? d.storage : "";
      if (gapTo < gapFrom || words.size() + closes + opens > gapTo - gapFrom || (k > 0 && k < d.kept.size() && gapTo == gapFrom))
        return false;
      std::string text(gapTo - gapFrom, ' ');
      text.replace(closes ? 1 : 0, words.size(), words);
      if (closes)
        text[0] = ')';
      if (opens)
        text.back() = '(';
      gaps.push_back({gapFrom, gapTo});
      written.push_back(std::string(k == 0 && noreturn ? "[[noreturn]] " : "") + (closes ? ")" : "") + words +
                        (k > 0 && k < d.kept.size() ? " " : "") + (opens ? "(" : ""));
      parse.push_back(text);
    }
    Preprocessed::DeclarationUse use{uint32_t(i), uint32_t(close + 1), written, {}};
    for (size_t k = 0; k < gaps.size(); ++k)
    {
      for (size_t c = 0; c < parse[k].size(); ++c)
        if (t[gaps[k].first + c] != '\n' && t[gaps[k].first + c] != '\r')
          t[gaps[k].first + c] = parse[k][c];
      if (k + 1 < gaps.size())
        use.args.push_back({uint32_t(gaps[k].second), uint32_t(gaps[k + 1].first)});
    }
    p.declarationUses.push_back(std::move(use));
    return true;
  };
  // Whether the token before offset at, on its line, is an integer literal, and whether the one after offset end is one
  // that ends an expression (`,` `)` `]` `}` `;` `:`): a signed number's macro there is a subtraction or an addition
  // (CMacros::signedNumber), as nothing else could be; elsewhere it stays the constant it is.
  auto afterIntegerLiteral = [&](size_t at)
  {
    size_t e = at;
    while (e > 0 && (t[e - 1] == ' ' || t[e - 1] == '\t'))
      --e;
    size_t b = e;
    while (b > 0 && isalnum((unsigned char)t[b - 1]))
      --b;
    if (b == e || !isdigit((unsigned char)t[b]) || (b > 0 && (isIdentChar(t[b - 1]) || t[b - 1] == '.' || t[b - 1] == '\'')))
      return false;
    bool hex = e - b > 2 && t[b] == '0' && (t[b + 1] == 'x' || t[b + 1] == 'X');
    for (size_t k = b + (hex ? 2 : 0); k < e; ++k)
      if (!(hex ? isxdigit((unsigned char)t[k]) : isdigit((unsigned char)t[k])) && !strchr("uUlL", t[k]))
        return false;
    return true;
  };
  // Whether the token before offset at, on its line, is a declaration's type: a name, a type's keyword or a qualifier, not a
  // word an expression follows (`return`, `case`, `sizeof`). A function-like macro whose body is a declarator's `*`s and
  // its parameter is that declarator there (CMacros::pointerTo).
  auto afterDeclarationType = [&](size_t at)
  {
    size_t e = at;
    while (e > 0 && (t[e - 1] == ' ' || t[e - 1] == '\t'))
      --e;
    size_t b = e;
    while (b > 0 && isIdentChar(t[b - 1]))
      --b;
    if (b == e || isdigit((unsigned char)t[b]))
      return false;
    static const std::set<std::string> expressionWords = {"return", "case", "sizeof", "else", "do", "goto", "typeof", "__typeof__",
                                                          "_Alignof", "alignof", "defined"};
    return !expressionWords.count(t.substr(b, e - b));
  };
  auto beforeExpressionEnd = [&](size_t at)
  {
    while (at < t.size() && (t[at] == ' ' || t[at] == '\t' || t[at] == '\r' || t[at] == '\n'))
      ++at;
    return at < t.size() && strchr(",)]};:", t[at]);
  };
  bool lineStart = true;
  CodePlace place;
  for (size_t i = 0; i < t.size();)
  {
    char c = t[i];
    if (c == '\n')
    {
      lineStart = true;
      ++i;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\r')
    {
      ++i;
      continue;
    }
    if (lineStart && c == '#')
    {
      // A preprocessor line, continuations included.
      while (i < t.size() && t[i] != '\n')
        i += t[i] == '\\' && i + 1 < t.size() && t[i + 1] == '\n' ? 2 : 1;
      place.statement = i;
      continue;
    }
    lineStart = false;
    if (c == '/' && i + 1 < t.size() && t[i + 1] == '/')
    {
      while (i < t.size() && t[i] != '\n')
        ++i;
      continue;
    }
    if (c == '/' && i + 1 < t.size() && t[i + 1] == '*')
    {
      size_t end = t.find("*/", i + 2);
      i = end == std::string::npos ? t.size() : end + 2;
      continue;
    }
    if (c == 'R' && i + 1 < t.size() && t[i + 1] == '"' && (i == 0 || !isIdentChar(t[i - 1])))
    {
      // A raw string: R"delimiter( ... )delimiter".
      size_t open = t.find('(', i + 2);
      if (open != std::string::npos)
      {
        std::string close = ")" + t.substr(i + 2, open - i - 2) + "\"";
        size_t end = t.find(close, open);
        i = end == std::string::npos ? t.size() : end + close.size();
        place.before = i - 1;
        continue;
      }
    }
    if (size_t literal = quotedEnd(t, i); literal != std::string::npos)
    {
      i = literal;
      place.before = i - 1;
      continue;
    }
    if (!(isalpha((unsigned char)c) || c == '_') || (i > 0 && isIdentChar(t[i - 1])))
    {
      place.add(i, c);
      ++i;
      continue;
    }
    size_t end = i;
    while (end < t.size() && isIdentChar(t[end]))
      ++end;
    std::string name = t.substr(i, end - i);
    size_t open = end;
    while (open < t.size() && (t[open] == ' ' || t[open] == '\t' || t[open] == '\r' || t[open] == '\n'))
      ++open;
    bool call = open < t.size() && t[open] == '(';
    if (cMacros && (name == "unsigned" || name == "signed"))
    {
      // C: `unsigned const char` (gzread.c) is `const unsigned char`, the qualifiers first, for the
      // parse and the conversion (the same length: the words reordered).
      std::vector<std::string> words = {name}, qualifiers;
      size_t k = end, last = end;
      for (;;)
      {
        size_t w = k;
        while (w < t.size() && (t[w] == ' ' || t[w] == '\t'))
          ++w;
        size_t we = w;
        while (we < t.size() && isIdentChar(t[we]))
          ++we;
        std::string word = t.substr(w, we - w);
        if (word == "const" || word == "volatile")
          qualifiers.push_back(word);
        else if (word == "char" || word == "short" || word == "int" || word == "long")
          words.push_back(word);
        else
          break;
        k = last = we;
      }
      if (!qualifiers.empty() && words.size() > 1)
      {
        std::string reordered;
        for (const std::string& q : qualifiers)
          reordered += q + " ";
        for (size_t w = 0; w < words.size(); ++w)
          reordered += (w ? " " : "") + words[w];
        reordered.resize(last - i, ' ');
        blank(i, last, reordered);
        t.replace(i, last - i, reordered);
        end = last;
      }
    }
    else if (name == "__try")
      blank(i, end, "try");
    else if (name == "__except" && call)
    {
      size_t close = closing(open);
      if (close != std::string::npos)
      {
        blank(i, close + 1, "catch (...)");
        end = close + 1;
      }
    }
    else if (name == "FORMAT_STRING" && call)
    {
      // (a parameter's: another of the name, `const char* FORMAT_STRING(int code);`, is the program's function)
      const char before = place.before == std::string::npos ? '\0' : t[place.before];
      if (size_t close = closing(open); close != std::string::npos)
        p.hiddenNames.push_back({name, uint32_t(i), uint32_t(open + 1), uint32_t(close), before == '(' || before == ','});
      end = open + 1;
      place.add(open, '(');
    }
    else if (auto type = systemTypes ? systemTypes->find(name) : SystemTypes::const_iterator();
             systemTypes && type != systemTypes->end() && !(i > 0 && (t[i - 1] == '.' || t[i - 1] == '>')))
    {
      // C: a system header's macro of type words and qualifiers (systemTypeMacros: X11's `#define _Xconst const`), before
      // a `(` too (`Bool (*predicate)()`): its words written, and read by the parse where they fit in the name's place,
      // else the name, which the parse reads as a type's
      blank(i, end, type->second);
      const std::string& parsed = type->second.size() <= end - i ? type->second : name;
      t.replace(i, parsed.size(), parsed);
    }
    else if (cMacros && cMacros->empty.count(name) && !call && !(i > 0 && (t[i - 1] == '.' || t[i - 1] == '>')))
      blank(i, end, ""); // (C: FAR, ZEXPORT)
    else if (cMacros && cMacros->noreturn.count(name) && !call && !(i > 0 && (t[i - 1] == '.' || t[i - 1] == '>')))
      blank(i, end, "[[noreturn]]"); // (C: SDL's `static SDL_NORETURN void SDL_AbortAssertion(void)`, CMacros::noreturn)
    else if (auto layout = cMacros ? cMacros->layoutAttributes.find(name) : decltype(cMacros->layoutAttributes.end()){};
             cMacros && layout != cMacros->layoutAttributes.end() && !call && !(i > 0 && (t[i - 1] == '.' || t[i - 1] == '>')))
      blank(i, end, layout->second); // (C: smb.h's `} PACK;` is `} ;` for the parse, `} __attribute__((packed));` written)
    else if (auto storage = cMacros ? cMacros->storage.find(name) : decltype(cMacros->storage.end()){};
             cMacros && storage != cMacros->storage.end() && !call && !cMacros->keyword.count(name)) // (STIN: a keyword's token)
    {
      // C: `MEM_STATIC` is `static inline`: the parse reads the words that fit in the name's place
      // (`static`), the conversion writes them all
      blank(i, end, storage->second);
      std::string fits;
      for (size_t a = 0; a <= storage->second.size();)
      {
        size_t space = storage->second.find(' ', a);
        if (space == std::string::npos)
          space = storage->second.size();
        if (space > end - i)
          break;
        fits = storage->second.substr(0, space);
        a = space + 1;
      }
      t.replace(i, fits.size(), fits);
    }
    else if (auto postfix = cMacros ? cMacros->postfix.find(name) : decltype(cMacros->postfix.end()){};
             cMacros && postfix != cMacros->postfix.end() && !call)
      blank(i, end, " " + postfix->second); // (C: `16 KB` is 16 for the parse, `16 *(1 <<10)` written)
    else if (auto sign = cMacros ? cMacros->signedNumber.find(name) : decltype(cMacros->signedNumber.end()){};
             cMacros && sign != cMacros->signedNumber.end() && !call && afterIntegerLiteral(i) && beforeExpressionEnd(end))
      blank(i, end, " " + sign->second); // (C: `0 tDAYZONE` is 0 for the parse, `0  -60` written, 0 - 60 as C reads it)
    else if (cMacros && cMacros->pointer.count(name) && !call)
    {
      blank(i, end, "*"); // (C: glad's APIENTRYP)
      t[i] = '*';
    }
    else if (auto keep = cMacros ? cMacros->keepArgument.find(name) : decltype(cMacros->keepArgument.end()){};
             cMacros && keep != cMacros->keepArgument.end() && call)
    {
      // C: `TRIO_PROTO_SCANF((const char *format, ...), 1)` is its argument 0
      size_t close = closing(open);
      if (close != std::string::npos)
      {
        // the arguments' bounds, at depth 0
        std::vector<std::pair<size_t, size_t>> args;
        size_t from = open + 1;
        int depth = 0;
        for (size_t k = open + 1; k <= close; ++k)
        {
          char ch = t[k];
          if (size_t end = commentEnd(t, k); end != std::string::npos && end <= close)
          {
            k = end - 1; // (a comment: no commas, no literals)
            continue;
          }
          if (size_t literal = quotedEnd(t, k); literal != std::string::npos)
          {
            k = literal - 1;
            continue;
          }
          if (ch == '(')
            ++depth;
          else if (ch == ')' && depth > 0)
            --depth;
          else if ((ch == ',' && depth == 0) || k == close)
          {
            args.push_back({from, k});
            from = k + 1;
          }
        }
        if (keep->second < args.size())
        {
          blank(i, args[keep->second].first, "");
          blank(args[keep->second].second, close + 1, "");
          end = close + 1;
        }
      }
    }
    else if (auto declaration = cMacros ? cMacros->declaration.find(name) : decltype(cMacros->declaration.end()){};
             cMacros && declaration != cMacros->declaration.end() && call && declarationSeen(i, open, declaration->second))
      end = open + 1;
    else if (auto kept = cMacros ? cMacros->keepParenthesizedArgument.find(name)
                                 : decltype(cMacros->keepParenthesizedArgument.end()){};
             cMacros && kept != cMacros->keepParenthesizedArgument.end() && call)
    {
      // C: `png_voidcast(png_structrp, png_malloc_warn(...))` is `(png_malloc_warn(...))` and `png_aligncast(png_uint_32p,
      // dp)` `(void*)(dp)`, for the parse and the conversion, which types the value and writes the cast C's assignment
      // makes of a void* (cConvertPointer): the argument in the use's parentheses, the body's cast where the name was (no
      // postfix operator of C applies to the void* a cast gives, which the body's parentheses around it would group)
      size_t close = closing(open);
      const auto& [index, cast] = kept->second;
      std::vector<std::pair<size_t, size_t>> args;
      if (close != std::string::npos && cast.size() <= open - i)
      {
        size_t from = open + 1;
        int depth = 0;
        for (size_t k = open + 1; k <= close; ++k)
        {
          char ch = t[k];
          if (size_t end = commentEnd(t, k); end != std::string::npos && end <= close)
          {
            k = end - 1; // (a comment: no commas, no literals)
            continue;
          }
          if (size_t literal = quotedEnd(t, k); literal != std::string::npos)
          {
            k = literal - 1;
            continue;
          }
          if (ch == '(')
            ++depth;
          else if (ch == ')' && depth > 0)
            --depth;
          else if ((ch == ',' && depth == 0) || k == close)
          {
            args.push_back({from, k});
            from = k + 1;
          }
        }
      }
      if (index < args.size())
      {
        // (the argument without the blanks around it, as the preprocessor writes it: vorbis's `MULT_NORM( r0 * cPI1_8 )`)
        size_t first = args[index].first, last = args[index].second;
        while (first < last && (t[first] == ' ' || t[first] == '\t'))
          ++first;
        while (last > first && (t[last - 1] == ' ' || t[last - 1] == '\t'))
          --last;
        blank(i, open, cast);
        t.replace(i, cast.size(), cast);
        blank(open + 1, first, "");
        blank(last, close, "");
        end = open + 1;
      }
    }
    else if (cMacros && cMacros->dropFirst.count(name) && call)
    {
      // C: `TRIO_ARGS2((format, args), char *format, va_list args)` is `(char *format, va_list
      // args)`: the name and its first argument go, the call's parentheses stay
      size_t close = closing(open);
      size_t first = open + 1;
      while (first < t.size() && (t[first] == ' ' || t[first] == '\t'))
        ++first;
      size_t firstClose = first < t.size() && t[first] == '(' ? closing(first) : std::string::npos;
      size_t comma = firstClose == std::string::npos ? std::string::npos : t.find_first_not_of(" \t\r\n", firstClose + 1);
      if (close != std::string::npos && comma != std::string::npos && t[comma] == ',')
      {
        blank(i, end, "");
        blank(open + 1, comma + 1, "");
      }
    }
    else if (cMacros && cMacros->emptyCall.count(name) && call)
    {
      // C: a call of a macro that is nothing (`Tracev((stderr, "..."));`) goes with its arguments
      size_t close = closing(open);
      if (close != std::string::npos)
      {
        blank(i, close + 1, "");
        end = close + 1;
      }
    }
    else if (auto pointer = cMacros ? cMacros->pointerTo.find(name) : decltype(cMacros->pointerTo.end()){};
             cMacros && pointer != cMacros->pointerTo.end() && call && afterDeclarationType(i) && pointer->second.size() <= open - i)
    {
      // C: `DES_key_schedule DESKEYARG(ks)` is `DES_key_schedule *ks`, for the parse and the conversion (the `*`s where
      // the name was, the parentheses gone)
      size_t close = closing(open);
      if (close != std::string::npos)
      {
        blank(i, open + 1, pointer->second);
        t.replace(i, pointer->second.size(), pointer->second);
        blank(close, close + 1, "");
      }
      end = open + 1;
    }
    else if (cMacros && cMacros->identity.count(name) && call)
    {
      // C: `OF((voidpf opaque))` is its argument
      size_t close = closing(open);
      if (close != std::string::npos)
      {
        blank(i, open + 1, "");
        blank(close, close + 1, "");
      }
      end = open + 1;
    }
    else if (systemMacros && call && systemMacros->count(name) && !(i > 0 && (t[i - 1] == '.' || t[i - 1] == '>')))
    {
      // C: a system header's macro whose call is a type, `struct`, `union` or `enum` and a tag (OpenSSL's
      // `STACK_OF(X509) *ca`): written so, its tag (or the call as one name) the type the parse reads there. A call
      // that is a value is the conversion's, which writes it out as C expands it (FileConverter's LocalMacro).
      size_t close = closing(open);
      if (close != std::string::npos && t.find('\n', i) > close)
      {
        std::vector<std::string> args;
        int depth = 0;
        size_t from = open + 1;
        for (size_t k = open; k <= close; ++k)
        {
          char ch = t[k];
          if (size_t end = commentEnd(t, k); end != std::string::npos && end <= close)
          {
            k = end - 1; // (a comment: no commas, no literals)
            continue;
          }
          if (size_t literal = quotedEnd(t, k); literal != std::string::npos)
          {
            k = literal - 1;
            continue;
          }
          if (ch == '(' || ch == '[' || ch == '{')
            ++depth;
          else if ((ch == ')' || ch == ']' || ch == '}') && --depth == 0)
            args.push_back(t.substr(from, k - from));
          else if (ch == ',' && depth == 1)
          {
            args.push_back(t.substr(from, k - from));
            from = k + 1;
          }
        }
        for (std::string& a : args)
        {
          size_t f = a.find_first_not_of(" \t"), l = a.find_last_not_of(" \t");
          a = f == std::string::npos ? std::string() : a.substr(f, l + 1 - f);
        }
        if (args.size() == 1 && args[0].empty() && systemMacros->at(name).first.empty())
          args.clear();
        std::set<std::string> active;
        std::string expansion = expandSystemMacroCall(*systemMacros, name, args, active);
        std::vector<std::string> words;
        for (size_t w = 0; (w = expansion.find_first_not_of(" \t\r\n", w)) != std::string::npos;)
        {
          size_t e = expansion.find_first_of(" \t\r\n", w);
          words.push_back(expansion.substr(w, e == std::string::npos ? std::string::npos : e - w));
          w = e;
        }
        bool type = words.size() >= 2 && (words[words.size() - 2] == "struct" || words[words.size() - 2] == "union" || words[words.size() - 2] == "enum") &&
                    (isalpha((unsigned char)words.back()[0]) || words.back()[0] == '_') &&
                    std::all_of(words.back().begin(), words.back().end(), isIdentChar) &&
                    std::all_of(words.begin(), words.end() - 2, [](const std::string& w) { return w == "const" || w == "volatile"; });
        if (type)
        {
          std::string parsed = words.back();
          if (parsed.size() > close + 1 - i)
          {
            parsed = t.substr(i, close + 1 - i);
            for (char& ch : parsed)
              if (!isIdentChar(ch))
                ch = '_';
          }
          std::string written;
          for (const std::string& w : words)
            written += (written.empty() ? "" : " ") + w;
          blank(i, close + 1, written);
          t.replace(i, parsed.size(), parsed);
          end = close + 1;
        }
      }
    }
    else if (windowsMacrosOfNothing.count(name))
      p.hiddenNames.push_back({name, uint32_t(i), uint32_t(end), 0, macroOfNothingPlace(t, place, end)});
    else if (auto known = knownMacros.find(name); known != knownMacros.end() && known->second.empty() && !ownMacros.count(name))
    {
      // Called, it goes with its arguments (FORMAT_ATTR(4, 5), ZoneScopedNC("name", color)).
      size_t close = call ? closing(open) : std::string::npos;
      if (close != std::string::npos)
        end = close + 1;
      blank(i, end, "");
    }
    if (!isspace((unsigned char)t[end - 1])) // (what is blanked is no code)
      place.before = end - 1;
    i = end;
  }
}

namespace
{
  // (SourceEdits.inl)
  std::string cppBraceMacrosWrittenOut(const std::string& configured, std::string_view text, const std::vector<Preprocessed::BraceUse>& uses,
                                       const std::set<std::string>& inCodeOnly);
  std::set<std::string> declaratorNameMacros(const std::map<std::string, std::set<std::pair<std::vector<std::string>, std::string>>>& definitions,
                                             const std::set<std::string>& other);
  std::string macrosNotReadWrittenOut(const std::string& configured, std::string_view text, const std::vector<Preprocessed::MacroUse>& uses,
                                      const std::function<std::vector<uint32_t>(const std::string&)>& errorsIn);
}

struct SourceConfiguration::Impl
{
  // A header as the program imports it (C: without the library's own defines, its *_IMPLEMENTATION
  // switches): the configured text, the branches it leaves out blank.
  std::string interfaceConfigured(size_t i)
  {
    return preprocessText(texts[i], [&](const std::string& name, bool angled, const MacroTable&, const std::set<std::string>&, const FileSet&,
                                        uint32_t) -> const Preprocessed*
    {
      size_t j = resolve(i, name, angled);
      return j == SIZE_MAX ? nullptr : of(j);
    }, &defines, &cLibraryBase, cBuild, systemHeaders()).configured;
  }

  // The file a `#include` in file i names, among the configured ones: next to file i, or under a
  // root or the directory above it (`<Util/X.hpp>` under src, `<CommonUtil/X.hpp>` under libraries).
  // A C library's include directories come first, in their order, as its C build looks there (SDL3's `#include
  // "SDL_build_config.h"` in src/SDL_internal.h found Factorio's build_config_linux/'s, the directory of an input,
  // before kpp-native's sdl-linux/, the include directory before it, whose #undef lines leave out Wayland and
  // PipeWire). A C library's `#include <header>` is looked for as C compilers look for it: never beside file i, and
  // under the roots that are directories only (cRoots), as a root that is a file (each file a config's sources.txt
  // names) is no include directory: OpenSSL's include/internal/e_os.h includes <time.h>, the C library's, which
  // its own include/internal/time.h beside it, also an input, is not.
  size_t resolve(size_t i, const std::string& name, bool angled = false) const
  {
    std::filesystem::path spelled(name);
    bool cAngled = cBuild && angled;
    std::vector<std::filesystem::path> candidates;
    if (!cAngled)
      candidates.push_back(paths[i].parent_path() / spelled);
    for (const auto& directory : includeDirectories)
      candidates.push_back(directory / spelled);
    for (const auto& root : cAngled ? cRoots : roots)
    {
      candidates.push_back(root / spelled);
      candidates.push_back(root.parent_path() / spelled);
    }
    for (const auto& c : candidates)
      if (auto it = byPath.find(pathKeyOf(c)); it != byPath.end() && it->second != i)
        return it->second;
    return SIZE_MAX;
  }

  // (C: the file name of the header whose macros a header's includers give it first, includer-headers.txt: its own
  // line's, or the `*` line's for any other header of the library but the provider itself; empty for none)
  std::string providerNameOf(const std::filesystem::path& header) const
  {
    std::string name = header.filename().string();
    if (auto ih = cIncluderHeaders.find(name); ih != cIncluderHeaders.end())
      return ih->second;
    if (auto all = cIncluderHeaders.find("*"); all != cIncluderHeaders.end() && header.extension() == ".h" && name != all->second)
      return all->second;
    return std::string();
  }

  // (C: the input whose macros a header's includers give it first, includer-headers.txt, or SIZE_MAX)
  size_t providerOf(size_t i) const
  {
    if (!cBuild)
      return SIZE_MAX;
    std::string name = providerNameOf(paths[i]);
    if (name.empty())
      return SIZE_MAX;
    size_t provider = SIZE_MAX;
    for (size_t k = 0; k < paths.size(); ++k)
      if (paths[k].filename().string() == name)
        provider = k;
    return provider;
  }

  // An #include line that a file's preprocessing reads: the file, the macros there, which of them a system header gave,
  // the `#pragma once` files included before there, the line's offset, and its header as written and whether it is
  // written <header>.
  struct IncludeSite
  {
    size_t includer;
    const MacroTable& table;
    const std::set<std::string>& system;
    const FileSet& once;
    uint32_t at;
    const std::string& name;
    bool angled;
  };

  // The headers file i's #include lines include, as `of` has them (with the files that include each, includers, but
  // in a run of the file where it is included, headerInContext).
  IncludedHeader includedBy(size_t i, bool recordIncluders = true)
  {
    return [this, i, recordIncluders](const std::string& name, bool angled, const MacroTable& here, const std::set<std::string>& hereSystem,
                                      const FileSet& hereOnce, uint32_t at) -> const Preprocessed*
    {
      size_t j = resolve(i, name, angled);
      if (j == SIZE_MAX)
        return nullptr;
      if (recordIncluders)
        includers[j].insert(i);
      if (!running.empty())
      {
        const Run& run = runs[running.back()];
        reaches[run.root][j].push_back(run.parent == SIZE_MAX ? at : run.at);
        if (run.parent == SIZE_MAX)
          includeLines[run.root].push_back({at, j});
      }
      IncludeSite site{i, here, hereSystem, hereOnce, at, name, angled};
      return of(j, &site);
    };
  }

  // File i preprocessed, once; `site`, where an #include line includes it. One being preprocessed, which an #include
  // of an include cycle includes again, is preprocessed there (atInclude).
  const Preprocessed* of(size_t i, const IncludeSite* site = nullptr)
  {
    if (state[i] == 2)
      return results[i].get();
    if (state[i] == 1)
      return site ? atInclude(i, *site) : nullptr;
    size_t includer = site ? site->includer : SIZE_MAX;
    // (C: a header its includers give a provider's macros first, includer-headers.txt: configured with them. A
    // provider that includes the header itself gives the macros it has where it includes it (curl's curl_setup.h,
    // which includes the configuration, defines its own macros and then includes curl_setup_once.h, which tests
    // them; opus's SigProc_FIX.h, which defines its macros before including Inlines.h): the header is preprocessed
    // there, the provider going on with what the header leaves defined. So does one that reaches it through headers
    // it includes, each preprocessed so where the provider reaches it (runOf): SDL3's SDL_internal.h, which every
    // file of SDL3's includes first, defines _GNU_SOURCE, includes stdlib.h and float.h and then SDL.h, which
    // includes SDL_stdinc.h, whose `#ifndef alloca` and `#ifdef FLT_EPSILON` the C build answers by them. Any other
    // provider gives what it leaves defined, preprocessed first.)
    std::string providerName = cBuild ? providerNameOf(paths[i]) : std::string();
    size_t provider = providerName.empty() ? SIZE_MAX : providerOf(i);
    if (provider != SIZE_MAX && provider != i && state[provider] == 0)
    {
      of(provider);
      if (state[i] == 2)
        return results[i].get();
    }
    state[i] = 1;
    MacroTable withProvider;
    std::set<std::string> providerSystem;
    const MacroTable* base = cBuild ? &cDefines : &programBase();
    if (auto fileBase = fileBases.find(i); fileBase != fileBases.end())
      base = &fileBase->second;
    const std::set<std::string>* baseSystem = nullptr;
    if (!providerName.empty())
    {
      bool reached = provider != SIZE_MAX && (provider == includer || (includer != SIZE_MAX && runOf[includer] == provider));
      if (reached && provider != i && site)
      {
        withProvider = site->table;
        base = &withProvider;
        baseSystem = &site->system;
        runOf[i] = provider;
      }
      else if (const Preprocessed* p = provider == SIZE_MAX || state[provider] != 2 ? nullptr : results[provider].get())
      {
        withProvider = cDefines;
        for (const auto& [name, body] : p->defined)
          withProvider[name] = body;
        base = &withProvider;
        providerSystem = p->systemDefined;
        baseSystem = &providerSystem;
      }
      else if (provider == SIZE_MAX)
        fprintf(stderr, "convert: %s's includer header %s is no input (includer-headers.txt)\n", paths[i].string().c_str(),
                providerName.c_str());
      else
        fprintf(stderr,
                "convert: %s is included, inside its includer header %s (includer-headers.txt), by %s, before %s gives it its "
                "macros\n",
                paths[i].string().c_str(), providerName.c_str(),
                includer == SIZE_MAX ? "no file" : paths[includer].string().c_str(), providerName.c_str());
    }
    // (a `#pragma once` file is one C skips where it includes itself again: atInclude)
    FileSet self;
    if (pragmaOnceOutsideGroups(i))
      self.insert(uint32_t(i));
    Running run(*this, i);
    auto result = std::make_unique<Preprocessed>(preprocessText(texts[i], includedBy(i), &defines, base, cBuild, includedSystemHeaders(), baseSystem,
                                                                headerInContext(i), &self, nullptr, nullptr, &varying, &fileUndefined,
                                                                braceMacros.empty() ? nullptr : &braceMacros, sited(), i < keptUses.size() && keptUses[i]));
    if (result->pragmaOnce && result->guard.empty())
      result->onceFile = uint32_t(i); // (`once` holds it where it was included: Preprocessed::guard)
    results[i] = std::move(result);
    resultFiles[results[i].get()] = i;
    state[i] = 2;
    checkCycles(i);
    return results[i].get();
  }

  // File i, being preprocessed (of), where an #include line of an include cycle includes it again (site): preprocessed
  // there, as C preprocesses it there, which the includer takes as it is (Preprocessed::atInclude). Bullet's
  // btSimplexSolverInterface.h defines NO_VIRTUAL_INTERFACE and includes btVoronoiSimplexSolver.h, which includes it
  // and tests the name: until 2026-12-08 the #include of a file being preprocessed was nothing, so that the latter,
  // preprocessed inside the former, had no NO_VIRTUAL_INTERFACE, and its class derived from btSimplexSolverInterface,
  // which the former defines as the class itself. C skips it where its `#pragma once` file was included; null past
  // 200 such runs deep. The converter converts file i as `of` preprocesses it, from its first line, which is how a file
  // that includes file i first has it: one that includes the includer first has file i as this run, and where the
  // two differ the conversion would differ from C there (checkCycles).
  const Preprocessed* atInclude(size_t i, const IncludeSite& site)
  {
    CycleRun cycle;
    cycle.file = i;
    cycle.includer = site.includer;
    cycle.at = site.at;
    cycle.name = site.name;
    cycle.angled = site.angled;
    if (site.once.count(uint32_t(i)))
    {
      // (C skips it there, `once` holding it: so does the includer)
      cycle.run = std::make_unique<Preprocessed>();
      cycle.run->atInclude = true;
      cycle.run->pragmaOnce = true;
      cycle.run->onceFile = uint32_t(i);
    }
    else
    {
      if (cycleDepth >= 200)
        return nullptr;
      FileSet once = site.once;
      if (pragmaOnceOutsideGroups(i))
        once.insert(uint32_t(i));
      ++cycleDepth;
      {
        Running run(*this, i, site.at);
        cycle.run = std::make_unique<Preprocessed>(preprocessText(texts[i], includedBy(i), &defines, &site.table, cBuild, includedSystemHeaders(),
                                                                  &site.system, headerInContext(i), &once, nullptr, nullptr, &varying, &fileUndefined,
                                                                  nullptr, sited()));
      }
      --cycleDepth;
      Preprocessed& run = *cycle.run;
      run.atInclude = true;
      if (run.pragmaOnce && run.guard.empty())
        run.onceFile = uint32_t(i);
      Preprocessed::Origin origin{run.guard, run.onceFile};
      if (std::find(run.cycled.begin(), run.cycled.end(), origin) == run.cycled.end())
        run.cycled.push_back(origin);
      // (compared with file i as `of` has it, unless C skips it there, its guard defined)
      if (run.guard.empty() || !site.table.count(run.guard))
      {
        cycle.table = site.table;
        cycle.system = site.system;
        cycle.once = site.once;
        cycle.compared = true;
      }
    }
    cycles.push_back(std::move(cycle));
    return cycles.back().run.get();
  }

  // File i's runs where an #include of an include cycle included it while it was preprocessed (atInclude), now that
  // `of` has preprocessed it: where C reads a run's lines otherwise than the converter, which converts the file as
  // `of` has it, an error at the #include line (cycleErrors), as at any #include where C reads a header otherwise
  // than the converter (preprocessText): its lines, or a macro its lines use.
  void checkCycles(size_t i)
  {
    const Preprocessed& converted = *results[i];
    for (CycleRun& cycle : cycles)
      if (cycle.file == i && cycle.compared)
      {
        // (as preprocessText's #include of a header: whether only predefines that some files' builds lack read otherwise)
        auto skips = [&](const Preprocessed::Origin& origin)
        {
          return origin.onceFile != UINT32_MAX ? cycle.once.count(origin.onceFile) : !origin.guard.empty() && cycle.table.count(origin.guard) != 0;
        };
        bool otherwise = false, membersMayDiffer = !fileUndefined.empty();
        for (const auto& [name, read] : converted.reads)
        {
          auto t = cycle.table.find(name);
          std::optional<std::string> value = t == cycle.table.end() ? std::nullopt : std::optional<std::string>(t->second);
          if (!(read.system && cycle.system.count(name)) && !sameMacro(value, read.value, includedSystemHeaders()) &&
              (read.origins.empty() || !std::all_of(read.origins.begin(), read.origins.end(), skips)))
          {
            otherwise = true;
            if (!fileUndefined.count(name))
            {
              membersMayDiffer = false;
              break;
            }
          }
        }
        if (std::string why = headerDifference(converted, *cycle.run, cycle.table, nullptr, membersMayDiffer && otherwise, includedSystemHeaders());
            !why.empty())
          cycleErrors.push_back({cycle.includer, Preprocessed::IncluderError{cycle.at, cycle.name,
                                                                             "an #include of " + (cycle.angled ? "<" + cycle.name + ">" : "\"" + cycle.name + "\"") +
                                                                             ", which reaches this file again by its own #include "
                                                                             "lines (an include cycle): " + (cBuild ? "C" : "C++") + " preprocesses it otherwise here, "
                                                                             "where a file includes this one first, than the converter, which converts a header once, "
                                                                             "as a file that includes it first has it: " + why}});
      }
    std::erase_if(cycles, [&](const CycleRun& cycle) { return cycle.file == i; });
  }

  // Whether file i has a `#pragma once` line outside its #if groups, which C reads wherever it includes the file.
  bool pragmaOnceOutsideGroups(size_t i)
  {
    if (pragmaOnceFiles.empty())
      pragmaOnceFiles.assign(texts.size(), -1);
    if (pragmaOnceFiles[i] >= 0)
      return pragmaOnceFiles[i] != 0;
    std::string_view text = texts[i];
    int depth = 0;
    bool once = false;
    for (size_t pos = 0; pos < text.size() && !once;)
    {
      size_t end = logicalLineEnd(text, pos, false);
      size_t p = text.find_first_not_of(" \t", pos);
      if (p < end && text[p] == '#')
      {
        size_t w = text.find_first_not_of(" \t", p + 1);
        size_t e = w;
        while (e < end && isalpha((unsigned char)text[e]))
          ++e;
        std::string_view word = w < end ? text.substr(w, e - w) : std::string_view();
        if (word == "if" || word == "ifdef" || word == "ifndef")
          ++depth;
        else if (word == "endif")
          --depth;
        else if (word == "pragma" && depth == 0)
        {
          size_t o = text.find_first_not_of(" \t", e);
          once = o < end && text.compare(o, 4, "once") == 0 && (o + 4 >= end || !isIdentChar(text[o + 4]));
        }
      }
      pos = end + 1;
    }
    pragmaOnceFiles[i] = once ? 1 : 0;
    return once;
  }

  // C++: a header whose code uses such macros that no file it includes defines (Preprocessed::undefinedBraceMacros), as its
  // includers define them before they include it: preprocessed again with those of which every #include of C++'s translation
  // units has the same definition (Site::macros; an #include in a header's own run, which has no includer's macros, says
  // nothing of one it has not). Until 2026-12-22 their names stayed: Eigen's Memory.h, which Eigen/Core includes after
  // Macros.h, uses `EIGEN_TRY {` and `EIGEN_CATCH(...) {`, and the parse, lost at them, took its namespace for closed.
  void braceMacrosAsIncluded()
  {
    if (std::any_of(results.begin(), results.end(), [](const auto& r) { return r && !r->undefinedBraceMacros.empty(); }))
      macrosAsIncluded(nullptr);
  }

  // Such headers (Site::macros), those of `headers` alone where given (by file), preprocessed again with the macros that
  // their includers agree on; returns them.
  std::vector<size_t> macrosAsIncluded(const std::vector<char>* headers)
  {
    const std::vector<char> unit = translationUnitRuns(), units = translationUnits();
    std::map<size_t, std::map<std::string, std::optional<std::string>>> agreed; // (nullopt: more than one)
    for (const Site& site : sites)
      if (unit[site.run] && (!headers || (*headers)[site.header]))
        for (const auto& [name, there] : site.macros)
          if (there || units[runs[site.run].root])
            if (auto [at, first] = agreed[site.header].emplace(name, there); !first && at->second != there)
              at->second.reset();
    std::vector<size_t> given;
    for (auto& [j, names] : agreed)
    {
      std::erase_if(names, [](const auto& name) { return !name.second; });
      if (names.empty())
        continue;
      MacroTable& base = fileBases.try_emplace(j, programBase()).first->second;
      for (const auto& [name, there] : names)
        base[name] = *there;
      runAgain(j);
      given.push_back(j);
    }
    return given;
  }

  // The #include lines of file i's own run looked at again (sites), for the macros that its headers ask for now
  // (Preprocessed::undefinedMacros): its result stays as it is.
  void includesAgain(size_t i)
  {
    std::unique_ptr<Preprocessed> kept = std::move(results[i]);
    resultFiles.erase(kept.get());
    state[i] = 0;
    of(i);
    resultFiles.erase(results[i].get());
    results[i] = std::move(kept);
    resultFiles[results[i].get()] = i;
  }

  // File i preprocessed again, its text or the macros it begins with being others now. The errors of its lines that were
  // found beside its run (laterErrors) stay.
  void runAgain(size_t i)
  {
    resultFiles.erase(results[i].get());
    results[i].reset();
    state[i] = 0;
    of(i);
    if (auto later = laterErrors.find(i); later != laterErrors.end())
      results[i]->includerErrors.insert(results[i]->includerErrors.end(), later->second.begin(), later->second.end());
  }
  std::map<size_t, std::vector<Preprocessed::IncluderError>> laterErrors;
  void addLaterError(size_t i, Preprocessed::IncluderError error)
  {
    results[i]->includerErrors.push_back(error);
    laterErrors[i].push_back(std::move(error));
  }

  // C++: the uses of the macros that open or close braces (braceMacros), which C++ reads as code where they stand and the
  // conversion's parse cannot read as a name, written out in each file as C has them there (Preprocessed::braceUses), a
  // header's as its own run has them, as the rest of it (an includer where C++ reads one otherwise has an error at its
  // #include: headerDifference), with those that its includers define (braceMacrosAsIncluded), where C++ reads them as
  // declarations at namespace scope (cppBraceMacrosWrittenOut), and the file preprocessed again so (editedTexts): the
  // conversion converts the code they make. Until 2026-12-08 their names stood where they were used, and the parse lost
  // the declarations after them: Blender's node_parser.h's `#define
  // NODE_SHADER_MATERIALX_BEGIN class MaterialXNodeParser ... {...}; materialx::NodeItem MaterialXNodeParser::compute() {
  // using NodeItem = materialx::NodeItem;`, whose uses in 67 shader nodes were 363 parse errors, and the 5 function and
  // geometry nodes built without WITH_MATERIALX, where node_shader_util.hh defines it as `bke::NodeMaterialXFunction
  // node_shader_materialx = nullptr;`, were errors (C++ has another macro there than the converter, which converts the
  // header once); json.hpp's NLOHMANN_JSON_NAMESPACE_BEGIN, whose inline namespace's name macros paste together
  // (braceMacroText), 73 parse errors. A file of an include cycle keeps its uses.
  void writeOutBraceMacros()
  {
    braceMacrosAsIncluded();
    const std::set<size_t> cycled = cycledFiles();
    for (size_t i = 0; i < results.size(); ++i)
    {
      if (!results[i] || results[i]->braceUses.empty() || cycled.count(i))
        continue;
      std::string written = cppBraceMacrosWrittenOut(results[i]->configured, texts[i], results[i]->braceUses, codeBraceMacros);
      if (!written.empty())
        preprocessEdited(i, std::move(written));
    }
  }

  // The files of the include cycles, whose runs (cycles) are of their texts as they are.
  std::set<size_t> cycledFiles() const
  {
    std::set<size_t> cycled;
    for (const CycleRun& cycle : cycles)
    {
      cycled.insert(cycle.file);
      cycled.insert(cycle.includer);
    }
    return cycled;
  }

  // File i preprocessed again, with the text `written` (editedTexts), whose lines are the text's: an error of one of them
  // that stays (laterErrors) is at its beginning.
  void preprocessEdited(size_t i, std::string written)
  {
    if (auto later = laterErrors.find(i); later != laterErrors.end())
      for (Preprocessed::IncluderError& error : later->second)
      {
        auto lines = std::count(texts[i].begin(), texts[i].begin() + std::min<size_t>(error.at, texts[i].size()), '\n');
        size_t at = 0;
        for (; lines > 0 && at < written.size(); ++at)
          lines -= written[at] == '\n';
        error.at = uint32_t(at);
      }
    std::string& edited = editedTexts[i];
    edited = std::move(written);
    texts[i] = edited;
    runAgain(i);
  }

  // C++: by file, whether its preprocessing (of) keeps the uses of the program's macros (Preprocessed::macroUses); empty
  // where none does.
  std::vector<char> keptUses;

  // Its text prepared for the parse (blankForParse).
  void blank(size_t i)
  {
    SystemMacros macros = systemMacros(*results[i]);
    SystemTypes types = systemTypesOf(i);
    blankForParse(*results[i], ownMacros[i], cBuild ? &cMacros : nullptr, macros.empty() ? nullptr : &macros,
                  types.empty() ? nullptr : &types);
    if (hidesNames)
      hideNames(i);
  }

  // The names of the macros that the conversion writes by name which are the program's own, by file: a macro of its own or
  // something else that has the name (OwnMacros.inl). knownMacrosDefined: those that a file of the program defines as the
  // conversion knows them. hidesNames: whether each file's are known, so that the others are hidden from the parse.
  std::vector<std::set<std::string>> ownMacros;
  std::set<std::string> knownMacrosDefined;
  bool hidesNames = false;
  // What a name is from a place in a file's text on: the macro that the conversion knows (Known: a #define of it), no macro
  // (Undefined: after an #undef line), or the program's own (Own: a macro of another text, or a declaration; Declared: a
  // declaration that may stand beside the macro, the program's own where the name is no macro). fallback: a #define that C++
  // reads only while the name is no macro (MacroLine).
  struct NameAt
  {
    enum class Is : uint8_t
    {
      Known,
      Undefined,
      Own,
      Declared
    };
    uint32_t at;
    std::string name;
    Is is;
    bool fallback = false;
  };
  using NamesAt = std::map<size_t, std::vector<NameAt>>; // (by file, in order)
  NamesAt macroNames;                                    // the #define and #undef lines that C++ reads
  std::vector<size_t> readersOf(const std::vector<size_t>& files) const;
  void placeMacroNames(size_t i);
  void findOwnMacros();
  void findOwnNames();
  void findDeclaredNames(const std::vector<ConvertInput>& inputs, SymbolTable& symbols);
  void addOwnNames(const NamesAt& names);
  void hideNames(size_t i);
  // The macros that the program's files give each other by place (GivenMacros.inl): by file, those that the other files give
  // it, in order; the names of them all, and of those that a macro's text names; and a header's uses of one that C++ reads
  // with one text in one translation unit and with another, or none, in another.
  std::vector<std::vector<GivenMacro>> givenMacros;
  std::set<std::string> macrosByPlace;
  // By file, the macros of one text that some file #undefs and that hold at each use in it.
  std::vector<std::set<std::string>> heldAtUses;
  struct ReadTwoWays
  {
    // A reading of the file: the translation unit's file, the #include line that does it (none, SIZE_MAX, where the file is
    // the unit's own), and the #define line of the name that holds in it (empty: it is no macro).
    struct Reading
    {
      size_t unit = SIZE_MAX, includer = SIZE_MAX;
      uint32_t at = 0;
      std::string line;
    };
    size_t file;
    std::string name;
    Reading one, other;
  };
  std::vector<ReadTwoWays> macrosReadTwoWays;
  void findGivenMacros();
  bool isHeldAtUses(const std::filesystem::path& p, const std::string& name) const
  {
    const size_t i = indexOf(p);
    return i < heldAtUses.size() && heldAtUses[i].count(name) != 0;
  }
  const std::vector<GivenMacro>* givenMacrosOf(const std::filesystem::path& p) const
  {
    const size_t i = indexOf(p);
    return i < givenMacros.size() ? &givenMacros[i] : nullptr;
  }
  const std::set<std::string>* ownMacrosOf(const std::filesystem::path& p) const
  {
    const size_t i = indexOf(p);
    return i < ownMacros.size() ? &ownMacros[i] : nullptr;
  }

  // An include cycle's run (atInclude) of a file, kept until `of` has preprocessed the file: compared with it there,
  // with the macros, the system header names and the `once` files where it was included, unless C skips it there.
  struct CycleRun
  {
    size_t file = 0, includer = 0;
    uint32_t at = 0;
    std::string name;
    bool angled = false;
    std::unique_ptr<Preprocessed> run;
    bool compared = false;
    MacroTable table;
    std::set<std::string> system;
    FileSet once;
  };
  std::vector<CycleRun> cycles;
  int cycleDepth = 0;
  // The errors checkCycles found, with the file whose #include line each is at, which SourceConfiguration's constructor
  // gives that file (Preprocessed::includerErrors) once every file is preprocessed.
  std::vector<std::pair<size_t, Preprocessed::IncluderError>> cycleErrors;
  std::vector<signed char> pragmaOnceFiles; // (pragmaOnceOutsideGroups: -1 not yet known)

  // File i's #include of a header that reads otherwise there than where it was preprocessed, of: the header
  // preprocessed as C does there (preprocessText's inContext), beside its preprocessing by of (`converted`), its own
  // such headers too; null past 200 of them deep, as deep as C compilers nest #include lines.
  HeaderInContext headerInContext(size_t i)
  {
    return [this, i](const std::string& name, bool angled, const MacroTable& here, const std::set<std::string>& hereSystem,
                     const FileSet& hereOnce, const PerturbedMacros& herePerturbed, uint32_t at) -> std::unique_ptr<Preprocessed>
    {
      size_t j = resolve(i, name, angled);
      if (j == SIZE_MAX || state[j] != 2 || contextDepth >= 200)
        return nullptr;
      ++contextDepth;
      Running run(*this, j, at);
      auto result = std::make_unique<Preprocessed>(preprocessText(texts[j], includedBy(j, false), &defines, &here, cBuild, includedSystemHeaders(), &hereSystem,
                                                                  headerInContext(j), &hereOnce, results[j].get(), &herePerturbed, &varying, &fileUndefined,
                                                                  nullptr, sited()));
      --contextDepth;
      if (result->pragmaOnce && result->guard.empty())
        result->onceFile = uint32_t(j);
      return result;
    };
  }
  int contextDepth = 0;

  // The runs of preprocessText that `of`, atInclude and headerInContext make, as they are made: each with the file it
  // preprocesses, for atInclude's and headerInContext's, which preprocess a header where an #include includes it, the
  // run whose #include line that is (SIZE_MAX for `of`'s), and the file whose `of` run that is in the end (root);
  // running, those being made, the innermost last; at, for a run made in another, the offset in the root's text of the
  // #include line whose run it is, or whose header's lines lead to it; ofRun, a file's run by `of`; reaches, by file, the
  // files that the #include lines of its runs include (includedBy), those of the runs made in its own among them, each
  // with the offsets in the file of the lines that lead to it.
  struct Run
  {
    size_t file, parent, root;
    uint32_t at;
  };
  std::vector<Run> runs;
  std::vector<size_t> running, ofRun;
  std::vector<std::map<size_t, std::vector<uint32_t>>> reaches;
  // By file, the #include lines that its run by `of` reads, in order: the offset and the file included.
  std::vector<std::vector<std::pair<uint32_t, size_t>>> includeLines;
  struct Running
  {
    Impl& impl;
    // (included: the offset of the #include line, in the file being preprocessed, where the file is preprocessed for it)
    Running(Impl& impl, size_t file, std::optional<uint32_t> included = std::nullopt) : impl(impl)
    {
      Run run{file, SIZE_MAX, file, 0};
      if (included && !impl.running.empty())
      {
        const Run& parent = impl.runs[impl.running.back()];
        run = {file, impl.running.back(), parent.root, parent.parent == SIZE_MAX ? *included : parent.at};
      }
      impl.runs.push_back(run);
      impl.running.push_back(impl.runs.size() - 1);
      if (!included)
      {
        impl.ofRun[file] = impl.runs.size() - 1;
        impl.includeLines[file].clear();
      }
    }
    ~Running() { impl.running.pop_back(); }
  };
  // C++: the #include lines of converted headers that C reads in those runs (preprocessText's includedHere): the run it
  // is in, the header, whether C reads it there as the converter did, and else the names C's #if lines read there
  // (Preprocessed::reads of its run there) whose value there is not the one the header's preprocessing begins with
  // (fileBases, programBase), with their value there, and the lines C drops there (Preprocessed::dropped, notReread).
  // A header is preprocessed once, as `of` has it, and converted so: one that every #include of C++'s translation units
  // reads otherwise, each with one value of a name its #if lines read, is preprocessed again with it
  // (headersAsIncluded), and its lines that every such #include drops are an error (checkHeadersAsIncluded). Until
  // 2026-12-13 a header was preprocessed with the build's macros alone: Eigen's StlFunctors.h, which Eigen/Core
  // includes after Macros.h defines EIGEN_COMP_CXXVER 20, kept its `#if (EIGEN_COMP_CXXVER < 17)` group of C++14's
  // unary_negate, as a header of `#if CXXVER < 17` `inline int pick(int)` kept the overload that C++ compiles in no
  // file, which a call of `pick(1)` then took over `pick(long)`, silently (each #include, C++ reading the header
  // otherwise there, dropping top-level declarations, which kpp has for every file: headerDifference).
  struct Site
  {
    size_t run, header;
    bool asConverted;
    std::vector<std::pair<std::string, std::optional<std::string>>> otherwise;
    std::vector<std::pair<uint32_t, uint32_t>> dropped;
    // (the header's Preprocessed::undefinedBraceMacros and undefinedMacros, and the braceMacros that the former's texts name,
    // the program's macros that the latter's do, with their definitions there)
    std::map<std::string, std::optional<std::string>> macros;
  };
  std::vector<Site> sites;
  std::unordered_map<const Preprocessed*, size_t> resultFiles; // (results' files)
  HeaderIncludedHere includedHere = [this](const Preprocessed& header, const Preprocessed* here, const MacroTable& table)
  {
    auto file = resultFiles.find(&header);
    if (running.empty() || file == resultFiles.end())
      return;
    Site site{running.back(), file->second, here == nullptr, {}, {}, {}};
    for (const auto& [asked, named] : {std::pair(&header.undefinedMacros, &defines), std::pair(&header.undefinedBraceMacros, &braceMacros)})
    {
      std::vector<std::string> names(asked->begin(), asked->end());
      while (!names.empty())
      {
        std::string name = std::move(names.back());
        names.pop_back();
        auto t = table.find(name);
        if (!site.macros.emplace(name, t == table.end() ? std::nullopt : std::optional<std::string>(t->second)).second || t == table.end())
          continue;
        identifiersIn(t->second, 0, t->second.size(), false, [&, named = named](const std::string& inner, size_t)
        {
          if (named->count(inner) && table.count(inner))
            names.push_back(inner);
        });
      }
    }
    if (here)
    {
      auto fileBase = fileBases.find(site.header);
      const MacroTable& base = fileBase != fileBases.end() ? fileBase->second : programBase();
      for (const auto& [name, read] : here->reads)
      {
        auto b = base.find(name);
        if (!read.system && !sameMacro(read.value, b == base.end() ? std::nullopt : std::optional<std::string>(b->second), includedSystemHeaders()))
          site.otherwise.emplace_back(name, read.value);
      }
      // (C's run there takes a group the converter's took and C skips, as it took it, where C read it before there, or
      // else as one C skips there: notReread)
      site.dropped = here->dropped;
      for (const Preprocessed::NotReread& group : here->notReread)
        site.dropped.push_back({group.begin, group.end});
    }
    sites.push_back(std::move(site));
  };
  const HeaderIncludedHere* sited() const { return cBuild ? nullptr : &includedHere; }
  // The headers preprocessed again with their includers' macros (headersAsIncluded), the files preprocessed again for
  // them in all (preprocessAgain), and the passes of `of` it took.
  std::set<size_t> givenIncludersMacros;
  int filesPreprocessedAgain = 0, includerPasses = 0;

  // C++: by file, whether it is a translation unit's: a file of a source's extension, or one that no #include includes.
  std::vector<char> translationUnits() const
  {
    std::vector<char> included(paths.size(), 0), unit(paths.size(), 0);
    for (const auto& files : reaches)
      for (const auto& [j, lines] : files)
        included[j] = 1;
    for (size_t i = 0; i < paths.size(); ++i)
    {
      std::string ext = paths[i].extension().string();
      unit[i] = !included[i] || ext == ".c" || ext == ".cc" || ext == ".cpp" || ext == ".cxx" || ext == ".c++" || ext == ".C" || ext == ".m" || ext == ".mm";
    }
    return unit;
  }

  // C++: the runs of C++'s translation units (sites): the `of` run of a file of one (translationUnits); the `of` run of a
  // header that an #include in such a run reads as the converter did; and the runs made where an #include in such a run
  // includes a header (headerInContext's, atInclude's). (Not a header's `of` run that its #include lines all read
  // otherwise: C++ includes it so nowhere.)
  std::vector<char> translationUnitRuns() const
  {
    std::vector<std::vector<size_t>> reached(runs.size());
    for (size_t r = 0; r < runs.size(); ++r)
      if (runs[r].parent != SIZE_MAX)
        reached[runs[r].parent].push_back(r);
    for (const Site& site : sites)
      if (site.asConverted && ofRun[site.header] != SIZE_MAX)
        reached[site.run].push_back(ofRun[site.header]);
    const std::vector<char> units = translationUnits();
    std::vector<char> unit(runs.size(), 0);
    std::vector<size_t> work;
    for (size_t i = 0; i < paths.size(); ++i)
      if (ofRun[i] != SIZE_MAX && units[i])
      {
        unit[ofRun[i]] = 1;
        work.push_back(ofRun[i]);
      }
    while (!work.empty())
    {
      size_t r = work.back();
      work.pop_back();
      for (size_t next : reached[r])
        if (!unit[next])
        {
          unit[next] = 1;
          work.push_back(next);
        }
    }
    return unit;
  }

  // C++, once `of` preprocessed every file: a header that no #include of C++'s translation units reads as the converter
  // did (sites), where they all have one value of a name its #if lines read otherwise there, gets it where its
  // preprocessing begins (fileBases), as C++ has it in every file that includes the header; those that did.
  std::vector<size_t> headersAsIncluded()
  {
    std::vector<char> unit = translationUnitRuns();
    struct Agreed
    {
      bool read = false, asConverted = false;
      std::vector<std::pair<std::string, std::optional<std::string>>> names;
    };
    std::vector<Agreed> agreed(paths.size());
    for (const Site& site : sites)
      if (unit[site.run])
      {
        Agreed& a = agreed[site.header];
        if (site.asConverted)
          a.asConverted = true;
        else if (!a.read)
        {
          a.read = true;
          a.names = site.otherwise;
        }
        else
          std::erase_if(a.names, [&](const std::pair<std::string, std::optional<std::string>>& name)
          {
            auto there = std::find_if(site.otherwise.begin(), site.otherwise.end(), [&](const auto& o) { return o.first == name.first; });
            return there == site.otherwise.end() || !sameMacro(there->second, name.second, includedSystemHeaders());
          });
      }
    std::vector<size_t> given;
    for (size_t j = 0; j < paths.size(); ++j)
      if (agreed[j].read && !agreed[j].asConverted && !agreed[j].names.empty())
      {
        MacroTable& base = fileBases.try_emplace(j, programBase()).first->second;
        for (const auto& [name, value] : agreed[j].names)
          if (value)
            base[name] = *value;
          else
            base.erase(name);
        givenIncludersMacros.insert(j);
        given.push_back(j);
      }
    return given;
  }

  // C++: a header's lines that the converter reads and that every #include of C++'s translation units drops, none
  // reading the header as the converter did (sites), where they have no one value of what it reads otherwise
  // (headersAsIncluded): code of no file of the program, which its conversion would make the program's. An error at
  // the first line of code of them (Preprocessed::includerErrors).
  void checkHeadersAsIncluded()
  {
    std::vector<char> unit = translationUnitRuns();
    using Lines = std::vector<std::pair<uint32_t, uint32_t>>;
    // (in order, those that overlap or touch one)
    auto sorted = [](Lines lines)
    {
      std::sort(lines.begin(), lines.end());
      Lines out;
      for (auto [begin, end] : lines)
        if (!out.empty() && begin <= out.back().second)
          out.back().second = std::max(out.back().second, end);
        else if (begin < end)
          out.push_back({begin, end});
      return out;
    };
    // (the [begin, end) of a's lines that b holds too, or does not: both sorted)
    auto both = [](const Lines& a, const Lines& b, bool in)
    {
      Lines out;
      size_t k = 0;
      for (auto [begin, end] : a)
      {
        while (k < b.size() && b[k].second <= begin)
          ++k;
        for (size_t m = k; m < b.size() && b[m].first < end && begin < end; ++m)
        {
          if (in)
            out.push_back({std::max(begin, b[m].first), std::min(end, b[m].second)});
          else if (b[m].first > begin)
            out.push_back({begin, b[m].first});
          begin = std::max(begin, b[m].second);
        }
        if (!in && begin < end)
          out.push_back({begin, end});
      }
      return out;
    };
    struct Dropped
    {
      bool read = false, asConverted = false;
      Lines lines;
      const Site* first = nullptr;
    };
    std::vector<Dropped> dropped(paths.size());
    for (const Site& site : sites)
      if (unit[site.run])
      {
        Dropped& d = dropped[site.header];
        if (site.asConverted)
          d.asConverted = true;
        else if (!d.read)
        {
          d.read = true;
          d.lines = sorted(site.dropped);
          d.first = &site;
        }
        else if (!d.lines.empty())
          d.lines = both(d.lines, sorted(site.dropped), true);
      }
    for (size_t j = 0; j < paths.size(); ++j)
    {
      const Dropped& d = dropped[j];
      if (!d.read || d.asConverted || d.lines.empty() || !results[j])
        continue;
      Preprocessed& p = *results[j];
      std::string text = significantText(p.configured);
      size_t at = SIZE_MAX;
      for (auto [begin, end] : both(d.lines, sorted(p.dropped), false))
      {
        for (size_t pos = begin; pos < end && pos < text.size() && at == SIZE_MAX;)
        {
          size_t lineEnd = std::min(logicalLineEnd(text, pos, false), text.size());
          size_t first = text.find_first_not_of(" \t\r\n", pos);
          if (first < lineEnd && first < end && text[first] != '#')
            at = first;
          pos = lineEnd + 1;
        }
        if (at != SIZE_MAX)
          break;
      }
      if (at == SIZE_MAX)
        continue;
      std::string why;
      if (!d.first->otherwise.empty())
      {
        const auto& [name, value] = d.first->otherwise.front();
        auto read = p.reads.find(name);
        why = " (its #if lines read " + name + ", which is " + shownMacro(value) + " where " + paths[runs[d.first->run].file].filename().string() +
              " includes it, and " + shownMacro(read == p.reads.end() ? std::nullopt : read->second.value) + " where the converter preprocessed it)";
      }
      addLaterError(j, {uint32_t(at), paths[j].generic_string(),
                        "C++ drops this line at every #include of the header, each reading it otherwise than the converter, which converts "
                        "a header once and reads the line" + why + ", with no one value of what they read otherwise, which the converter "
                        "would preprocess the header with: the conversion would make code that C++ compiles in none of the program's "
                        "files the program's"});
    }
  }

  // C++: the headers that headersAsIncluded gave their includers' macros (given), and the files whose runs read one of
  // them, directly or through the headers their #include lines include (reaches), to be preprocessed again (`of`
  // again: filesPreprocessedAgain counts them). Any other file's runs read none of them, and are as they were.
  void preprocessAgain(const std::vector<size_t>& given)
  {
    std::vector<std::vector<size_t>> readers(paths.size());
    for (size_t k = 0; k < reaches.size(); ++k)
      for (const auto& [j, lines] : reaches[k])
        readers[j].push_back(k);
    std::vector<char> again(paths.size(), 0);
    std::vector<size_t> work = given;
    for (size_t j : given)
      again[j] = 1;
    while (!work.empty())
    {
      size_t j = work.back();
      work.pop_back();
      for (size_t k : readers[j])
        if (!again[k])
        {
          again[k] = 1;
          work.push_back(k);
        }
    }
    for (size_t i = 0; i < paths.size(); ++i)
      if (again[i])
      {
        resultFiles.erase(results[i].get());
        results[i].reset();
        state[i] = 0;
        runOf[i] = SIZE_MAX;
        reaches[i].clear();
        ++filesPreprocessedAgain;
      }
    // (an include cycle's error is at an #include of a file that its header reaches again, both preprocessed again or
    // neither; the sites of the runs of those preprocessed again go, their runs being no translation unit's now)
    for (std::set<size_t>& files : includers)
      std::erase_if(files, [&](size_t k) { return again[k] != 0; });
    std::erase_if(cycleErrors, [&](const std::pair<size_t, Preprocessed::IncluderError>& error) { return again[error.first] != 0; });
    std::erase_if(sites, [&](const Site& site) { return again[runs[site.run].root] != 0; });
    cycles.clear();
    ownTypes.clear();
    ownExpressions.clear();
    ownObjects.clear();
  }
  void startPreprocessing()
  {
    runs.clear();
    running.clear();
    ofRun.assign(paths.size(), SIZE_MAX);
    reaches.assign(paths.size(), {});
    includeLines.assign(paths.size(), {});
    sites.clear();
    resultFiles.clear();
  }

  const Preprocessed* find(const std::filesystem::path& p) const
  {
    auto it = byPath.find(pathKeyOf(p));
    return it == byPath.end() ? nullptr : results[it->second].get();
  }

  CMacros cMacros; // with cSources
  std::vector<std::filesystem::path> includeDirectories; // with cSources: cIncludeDirectories
  bool cBuild = false;        // with cSources: preprocessed as factorio-in-kpp builds a C library
  MacroTable cDefines;        // then: cLibraryDefines and the library's defines.txt
  std::vector<std::string> cDefineErrors;          // defines.txt's lines that name no platform the converter knows, a system-macros-PLATFORM.txt's error
  std::map<std::string, std::string> cNameDefines; // the defines.txt ones that are a name (STBIW_ZLIB_COMPRESS=zlib_compress_stb_adapter)
  std::map<std::string, std::string> cStringDefines; // and those that are string literals (OpenSSL's OPENSSLDIR="/etc/ssl")
  std::set<std::string> cEmptyDefines;             // the defines.txt ones that are empty (trio's TRIO_PUBLIC=)
  std::set<std::string> cPrivateNames;             // private-names.txt: names the library keeps to its files (stb_truetype's stbrp_*)
  std::map<std::string, std::string> cIncluderHeaders; // includer-headers.txt: a header, by file name -> the header its includers include first
  MacroTable cLibraryBase;                         // cDefines without the library's defines.txt: how the program's imports see its headers
  std::set<std::string> cKnownUndefined;           // undefined.txt: the #if names the library's C build leaves undefined
  std::optional<SystemHeaders> cSystem;            // system-macros-PLATFORM.txt: its system headers, as its C (or C++) build finds them
  std::map<std::string, std::string> cSystemStrings; // and their string macros' literals (systemStringMacros)
  std::set<std::string> cSystemFunctions;            // and their function-like macros that are functions too (SystemHeaders)
  // The system headers' function-like macros a C file reaches, written out where its code calls them (systemFunctionMacros).
  SystemMacros systemMacros(const Preprocessed& p) const { return systemHeaders() ? systemFunctionMacros(p, cSystemFunctions) : SystemMacros(); }
  // And file i's macros of type words and qualifiers (systemTypeMacros), and a header the ones of the files whose #include
  // lines reach it, as it holds in their macros (SDL3's xsettings-client.h names Bool and includes nothing; its includer
  // xsettings-client.c includes X11's headers first): the parse reads them so in it (blankForParse) and the conversion
  // writes them out (convertToKpp). A name two of them have otherwise is none of them, in `differing` (an error of the
  // conversion: the header is converted once).
  SystemTypes systemTypesOf(size_t i, std::set<std::string>* differing = nullptr) const
  {
    return withIncluders(i, differing, [&](size_t k) -> const SystemTypes& { return ownSystemTypes(k); });
  }
  // And file i's object-like macros that are calls or members' paths (systemExpressionMacros), and a header the ones of
  // the files whose #include lines reach it, as systemTypesOf has them: the conversion writes them out (convertToKpp).
  SystemTypes systemExpressionsOf(size_t i, std::set<std::string>* differing = nullptr) const
  {
    if (!systemHeaders())
      return SystemTypes();
    if (!systemFunctions)
      systemFunctions = systemFunctionNames(cSystem->declarations);
    auto of = [&](const Preprocessed& p) { return systemExpressionMacros(p, *systemFunctions); };
    auto own = [&](size_t k) -> const SystemTypes& { return ownOf(ownExpressions, k, of); };
    return withIncluders(i, differing, own);
  }
  // And file i's object-like macros (systemObjectMacros), and a header the ones of the files whose #include lines reach
  // it, as systemTypesOf has them: the conversion expands them in an argument before a macro stringizes or pastes it.
  SystemTypes systemObjectsOf(size_t i, std::set<std::string>* differing = nullptr) const
  {
    return withIncluders(i, differing, [&](size_t k) -> const SystemTypes& { return ownOf(ownObjects, k, systemObjectMacros); });
  }
  // The text of one object-like macro of a system header's that file i reads, or, where i reads none of the name, the one
  // that the files have which include it, or those that include them: with the function-like macros of the system headers
  // that it calls written out (glibc's INT64_MAX, `(__INT64_C(9223372036854775807))`). None where they have two.
  std::optional<std::string> systemObjectOf(size_t i, const std::string& name) const
  {
    if (!cSystem || i >= results.size())
      return std::nullopt;
    auto textIn = [&](size_t k) -> std::optional<std::string>
    {
      if (!results[k])
        return std::nullopt;
      const Preprocessed& p = *results[k];
      auto entry = p.defined.find(name);
      if (entry == p.defined.end() || isFunctionMacroEntry(entry->second) || !p.systemDefined.count(name))
        return std::nullopt;
      SystemMacros called; // (by the text, or by the text of one of them)
      std::vector<std::string> open = {entry->second};
      while (!open.empty())
      {
        const std::string text = open.back();
        open.pop_back();
        identifiersIn(text, 0, text.size(), false, [&](const std::string& word, size_t)
        {
          auto function = p.defined.find(word);
          if (function != p.defined.end() && p.systemDefined.count(word) && !called.count(word))
            if (auto macro = functionMacroOfEntry(function->second))
            {
              open.push_back(macro->second);
              called.emplace(word, *std::move(macro));
            }
        });
      }
      std::set<std::string> active;
      return called.empty() ? entry->second : expandSystemMacroCalls(called, entry->second, active);
    };
    std::set<size_t> seen = {i}, files = {i};
    while (!files.empty())
    {
      std::set<std::string> found;
      std::set<size_t> next;
      for (size_t k : files)
      {
        if (std::optional<std::string> text = textIn(k))
          found.insert(*text);
        if (k < includers.size())
          for (size_t includer : includers[k])
            if (seen.insert(includer).second)
              next.insert(includer);
      }
      if (!found.empty())
        return found.size() == 1 ? std::optional<std::string>(*found.begin()) : std::nullopt;
      files = std::move(next);
    }
    return std::nullopt;
  }
  template <class Own> SystemTypes withIncluders(size_t i, std::set<std::string>* differing, Own own) const
  {
    if (!systemHeaders() || i >= results.size() || !results[i])
      return SystemTypes();
    SystemTypes out = own(i), given;
    std::set<std::string> otherwise;
    for (size_t k : includers[i])
      if (k != i && results[k])
        for (const auto& [name, body] : own(k))
          if (!out.count(name))
            if (auto [at, added] = given.emplace(name, body); !added && at->second != body)
              otherwise.insert(name);
    for (const auto& [name, body] : given)
      if (!otherwise.count(name))
        out.emplace(name, body);
    if (differing)
      *differing = otherwise;
    return out;
  }
  // (file i's own, once: a header such as SDL3's SDL_internal.h has every file of the library as an includer)
  const SystemTypes& ownSystemTypes(size_t i) const { return ownOf(ownTypes, i, systemTypeMacros); }
  template <class Of> const SystemTypes& ownOf(std::vector<std::optional<SystemTypes>>& cache, size_t i, Of of) const
  {
    if (cache.size() != results.size())
      cache.assign(results.size(), std::nullopt);
    if (!cache[i])
      cache[i] = of(*results[i]);
    return *cache[i];
  }
  mutable std::vector<std::optional<SystemTypes>> ownTypes, ownExpressions, ownObjects;
  mutable std::optional<std::set<std::string>> systemFunctions; // (systemFunctionNames, once)
  size_t indexOf(const std::filesystem::path& p) const
  {
    auto it = byPath.find(pathKeyOf(p));
    return it == byPath.end() ? SIZE_MAX : it->second;
  }
  const SystemHeaders* systemHeaders() const { return cBuild && cSystem ? &*cSystem : nullptr; }
  // The system headers whose #include defines their macros as a file is preprocessed: a C library's (systemHeaders), and a
  // C++ conversion's where its overrides have them (system-macros-PLATFORM.txt), which only its #if lines read.
  const SystemHeaders* includedSystemHeaders() const { return cSystem ? &*cSystem : nullptr; }
  std::vector<std::filesystem::path> paths;
  std::vector<std::string_view> texts;
  std::vector<std::filesystem::path> roots;
  std::vector<std::filesystem::path> cRoots; // the roots that are directories (resolve)
  std::map<std::string, size_t> byPath; // pathKeyOf -> index
  std::vector<std::unique_ptr<Preprocessed>> results;
  std::vector<char> state; // 0: not yet, 1: being preprocessed (an include cycle stops there), 2: done
  // C: the provider (includer-headers.txt) whose run reached the file, preprocessed where it did, or SIZE_MAX
  std::vector<size_t> runOf;
  std::vector<std::set<size_t>> includers; // the files whose #include lines of a file `of` read, by the file's index
  std::set<std::string> defines; // every name a `#define` of some file names, in any branch (C: not one only a fallback defines)
  // The names whose value can differ by where a file is included: those a #define or #undef of some file names, in
  // any branch, fallbacks too, and those a system header's #include or math.h's defines or leaves undefined (any
  // other has the build's value everywhere: an #if's read of it is the same at every #include, Preprocessed::reads).
  // C++: and the predefines a file's build lacks (file-undefines.txt).
  std::set<std::string> varying;
  // C++: the macros of the files whose build lacks some of the predefines, by input (file-undefines.txt): buildDefines()
  // without them, where the file's preprocessing begins (of); and the predefines some file lacks.
  std::map<size_t, MacroTable> fileBases;
  std::set<std::string> fileUndefined;
  // C++: the build's predefines and its compiler's feature tests, where its system headers list them
  // (SystemHeaders::featureTests: no -dM prints them), where a file's preprocessing begins (of, fileBases); without them
  // buildDefines() alone
  std::optional<MacroTable> programDefines;
  const MacroTable& programBase() const { return programDefines ? *programDefines : buildDefines(); }
  // C++: the macros that open or close braces (cppBraceMacroNames), whose uses `of` keeps (Preprocessed::braceUses), and
  // the texts it preprocessed with them written out instead of texts' (writeOutBraceMacros), by input.
  std::set<std::string> braceMacros;
  // (those of them that it writes out in code alone: cppBraceMacroNames' inCodeOnly)
  std::set<std::string> codeBraceMacros;
  std::map<size_t, std::string> editedTexts;
  std::map<std::string, std::string> cFallbacks; // C: the names only fallbacks define (`#ifndef M_PI` `#define M_PI ...`) -> the first one's file:line
};

// The function-like macros the C headers at paths define (in the branches their #if lines select, as
// the converter selects them), by name: parameters and body, the body on one line without comments,
// and C's NULL as nullptr. aliases, when given, gets the object-like macros that are another name,
// objects those whose body is string literals or a qualified name and that the headers leave
// defined, definedObjects every such macro they define (one a file #undefs at its end still holds
// before that).
// The names stdlib.h, string.h and stdio.h declare (their functions, macros and types, string.h's
// with errno.h's, which it includes), from the UCRT 10.0.26100.0 and MSVC 14.44 headers and the
// headers they include (stdlib.h's min and max left out: C's only). C++'s standard headers bring
// these three in, so converted code uses their names without including them; a library imports one
// where its files use a name of it (writeLibraryImports in convertSources).
const std::map<std::string, std::set<std::string>>& paddingHeaderNames()
{
  static const std::map<std::string, std::set<std::string>> names = []
  {
    static const std::pair<const char*, const char*> lists[] = {
    // (glibc's pthread.h, which libstdc++'s <thread> brings in: SystemUtil's Linux thread names)
    {"pthread.h", "pthread_self pthread_setname_np pthread_getname_np pthread_t "},
    {"stdlib.h",
     "EXIT_FAILURE EXIT_SUCCESS MB_CUR_MAX RAND_MAX _CALL_REPORTFAULT _CVTBUFSIZE _LDBL12 _LDOUBLE _LONGDOUBLE _MAX_DIR "
     "_MAX_DRIVE _MAX_ENV _MAX_EXT _MAX_FNAME _MAX_I64TOSTR_BASE10_COUNT _MAX_I64TOSTR_BASE16_COUNT _MAX_I64TOSTR_BASE2_COUNT "
     "_MAX_I64TOSTR_BASE8_COUNT _MAX_ITOSTR_BASE10_COUNT _MAX_ITOSTR_BASE16_COUNT _MAX_ITOSTR_BASE2_COUNT "
     "_MAX_ITOSTR_BASE8_COUNT _MAX_LTOSTR_BASE10_COUNT _MAX_LTOSTR_BASE16_COUNT _MAX_LTOSTR_BASE2_COUNT "
     "_MAX_LTOSTR_BASE8_COUNT _MAX_PATH _MAX_U64TOSTR_BASE10_COUNT _MAX_U64TOSTR_BASE16_COUNT _MAX_U64TOSTR_BASE2_COUNT "
     "_MAX_U64TOSTR_BASE8_COUNT _MAX_ULTOSTR_BASE10_COUNT _MAX_ULTOSTR_BASE16_COUNT _MAX_ULTOSTR_BASE2_COUNT "
     "_MAX_ULTOSTR_BASE8_COUNT _OUT_TO_DEFAULT _OUT_TO_MSGBOX _OUT_TO_STDERR _PTR_LD _REPORT_ERRMODE _WRITE_ABORT_MSG _abs64 "
     "_aligned_free _aligned_malloc _aligned_msize _aligned_offset_malloc _aligned_offset_realloc _aligned_offset_recalloc "
     "_aligned_realloc _aligned_recalloc _atodbl _atodbl_l _atof_l _atoflt _atoflt_l _atoi64 _atoi64_l _atoi_l _atol_l "
     "_atoldbl _atoldbl_l _atoll_l _beep _byteswap_uint64 _byteswap_ulong _byteswap_ushort _callnewh _calloc_base _countof "
     "_doserrno _dupenv_s _ecvt _ecvt_s _environ _errno _exit _expand _fcvt _fcvt_s _fmode _free_base _fullpath _gcvt _gcvt_s "
     "_get_doserrno _get_errno _get_fmode _get_invalid_parameter_handler _get_pgmptr _get_purecall_handler "
     "_get_thread_local_invalid_parameter_handler _get_wpgmptr _i64toa _i64toa_s _i64tow _i64tow_s _itoa _itoa_s _itow "
     "_itow_s _lfind _lfind_s _lrotl _lrotr _lsearch _lsearch_s _ltoa _ltoa_s _ltow _ltow_s _makepath _makepath_s "
     "_malloc_base _mblen_l _mbstowcs_l _mbstowcs_s_l _mbstrlen _mbstrlen_l _mbstrnlen _mbstrnlen_l _mbtowc_l _msize "
     "_msize_base _onexit _pgmptr _purecall_handler_m _putenv _putenv_s _realloc_base _recalloc _recalloc_base _rotl _rotl64 "
     "_rotr _rotr64 _searchenv _searchenv_s _set_abort_behavior _set_doserrno _set_errno _set_error_mode _set_fmode "
     "_set_invalid_parameter_handler _set_purecall_handler _set_thread_local_invalid_parameter_handler _seterrormode _sleep "
     "_splitpath _splitpath_s _strtod_l _strtof_l _strtoi64 _strtoi64_l _strtol_l _strtold_l _strtoll_l _strtoui64 "
     "_strtoui64_l _strtoul_l _strtoull_l _swab _sys_errlist _sys_nerr _ui64toa _ui64toa_s _ui64tow _ui64tow_s _ultoa "
     "_ultoa_s _ultow _ultow_s _wcstod_l _wcstof_l _wcstoi64 _wcstoi64_l _wcstol_l _wcstold_l _wcstoll_l _wcstombs_l "
     "_wcstombs_s_l _wcstoui64 _wcstoui64_l _wcstoul_l _wcstoull_l _wctomb_l _wctomb_s_l _wdupenv_s _wenviron _wfullpath "
     "_wgetenv _wgetenv_s _wmakepath _wmakepath_s _wperror _wpgmptr _wputenv _wputenv_s _wsearchenv _wsearchenv_s _wsplitpath "
     "_wsplitpath_s _wsystem _wtof _wtof_l _wtoi _wtoi64 _wtoi64_l _wtoi_l _wtol _wtol_l _wtoll _wtoll_l abort abs "
     "at_quick_exit atexit atof atoi atol atoll bsearch bsearch_s calloc div div_t ecvt environ errno exit fcvt free gcvt "
     "getenv getenv_s itoa labs ldiv ldiv_t lfind llabs lldiv lldiv_t lsearch ltoa malloc mblen mbstowcs mbstowcs_s mbtowc "
     "onexit onexit_t perror putenv qsort qsort_s quick_exit rand rand_s realloc srand strtod strtof strtol strtold strtoll "
     "strtoul strtoull swab sys_errlist sys_nerr system ultoa wcstod wcstof wcstol wcstold wcstoll wcstombs wcstombs_s "
     "wcstoul wcstoull wctomb wctomb_s "},
    {"string.h",
     "E2BIG EACCES EADDRINUSE EADDRNOTAVAIL EAFNOSUPPORT EAGAIN EALREADY EBADF EBADMSG EBUSY ECANCELED ECHILD ECONNABORTED "
     "ECONNREFUSED ECONNRESET EDEADLK EDEADLOCK EDESTADDRREQ EDOM EEXIST EFAULT EFBIG EHOSTUNREACH EIDRM EILSEQ EINPROGRESS "
     "EINTR EINVAL EIO EISCONN EISDIR ELOOP EMFILE EMLINK EMSGSIZE ENAMETOOLONG ENETDOWN ENETRESET ENETUNREACH ENFILE ENOBUFS "
     "ENODATA ENODEV ENOENT ENOEXEC ENOLCK ENOLINK ENOMEM ENOMSG ENOPROTOOPT ENOSPC ENOSR ENOSTR ENOSYS ENOTCONN ENOTDIR "
     "ENOTEMPTY ENOTRECOVERABLE ENOTSOCK ENOTSUP ENOTTY ENXIO EOPNOTSUPP EOTHER EOVERFLOW EOWNERDEAD EPERM EPIPE EPROTO "
     "EPROTONOSUPPORT EPROTOTYPE ERANGE EROFS ESPIPE ESRCH ETIME ETIMEDOUT ETXTBSY EWOULDBLOCK EXDEV STRUNCATE _NLSCMPERROR "
     "_SECURECRT_ERRCODE_VALUES_DEFINED _WCSTOK_DEPRECATED _doserrno _errno _get_doserrno _get_errno _memccpy _memicmp "
     "_memicmp_l _set_doserrno _set_errno _strcmpi _strcoll_l _strdup _strerror _strerror_s _stricmp _stricmp_l _stricoll "
     "_stricoll_l _strlwr _strlwr_l _strlwr_s _strlwr_s_l _strncoll _strncoll_l _strnicmp _strnicmp_l _strnicoll _strnicoll_l "
     "_strnset _strnset_s _strrev _strset _strset_s _strupr _strupr_l _strupr_s _strupr_s_l _strxfrm_l _wcscoll_l _wcsdup "
     "_wcserror _wcserror_s _wcsicmp _wcsicmp_l _wcsicoll _wcsicoll_l _wcslwr _wcslwr_l _wcslwr_s _wcslwr_s_l _wcsncoll "
     "_wcsncoll_l _wcsnicmp _wcsnicmp_l _wcsnicoll _wcsnicoll_l _wcsnset _wcsnset_s _wcsrev _wcsset _wcsset_s _wcstok _wcsupr "
     "_wcsupr_l _wcsupr_s _wcsupr_s_l _wcsxfrm_l errno memccpy memchr memcmp memcpy memcpy_s memicmp memmove memmove_s memset "
     "strcat strcat_s strchr strcmp strcmpi strcoll strcpy strcpy_s strcspn strdup strerror strerror_s stricmp strlen strlwr "
     "strncat strncat_s strncmp strncpy strncpy_s strnicmp strnlen strnlen_s strnset strpbrk strrchr strrev strset strspn "
     "strstr strtok strtok_s strupr strxfrm wcscat wcscat_s wcschr wcscmp wcscoll wcscpy wcscpy_s wcscspn wcsdup wcsicmp "
     "wcsicoll wcslen wcslwr wcsncat wcsncat_s wcsncmp wcsncpy wcsncpy_s wcsnicmp wcsnlen wcsnlen_s wcsnset wcspbrk wcsrchr "
     "wcsrev wcsset wcsspn wcsstr wcstok wcstok_s wcsupr wcswcs wcsxfrm "},
    {"stdio.h",
     "BUFSIZ EOF FILE FILENAME_MAX FOPEN_MAX L_tmpnam L_tmpnam_s SEEK_CUR SEEK_END SEEK_SET SYS_OPEN TMP_MAX TMP_MAX_S WEOF "
     "_FILE_DEFINED _IOB_ENTRIES _IOFBF _IOLBF _IONBF _NFILE _NO_CRT_STDIO_INLINE _NSTREAM_ _SWPRINTFS_DEPRECATED _SYS_OPEN "
     "_TMP_MAX_S _commode _fclose_nolock _fcloseall _fdopen _fflush_nolock _fgetc_nolock _fgetchar _fgetwc_nolock _fgetwchar "
     "_fileno _flushall _fprintf_l _fprintf_p _fprintf_p_l _fprintf_s_l _fputc_nolock _fputchar _fputwc_nolock _fputwchar "
     "_fread_nolock _fread_nolock_s _fscanf_l _fscanf_s_l _fseek_nolock _fseeki64 _fseeki64_nolock _fsopen _ftell_nolock "
     "_ftelli64 _ftelli64_nolock _fwprintf_l _fwprintf_p _fwprintf_p_l _fwprintf_s_l _fwrite_nolock _fwscanf_l _fwscanf_s_l "
     "_get_printf_count_output _get_stream_buffer_pointers _getc_nolock _getchar_nolock _getmaxstdio _getw _getwc_nolock "
     "_getwchar_nolock _getws_s _lock_file _pclose _popen _printf_l _printf_p _printf_p_l _printf_s_l _putc_nolock "
     "_putchar_nolock _putw _putwc_nolock _putwchar_nolock _putws _rmtmp _scanf_l _scanf_s_l _scprintf _scprintf_l "
     "_scprintf_p _scprintf_p_l _scwprintf _scwprintf_l _scwprintf_p _scwprintf_p_l _set_printf_count_output _setmaxstdio "
     "_snprintf _snprintf_c _snprintf_c_l _snprintf_l _snprintf_s _snprintf_s_l _snscanf _snscanf_l _snscanf_s _snscanf_s_l "
     "_snwprintf _snwprintf_l _snwprintf_s _snwprintf_s_l _snwscanf _snwscanf_l _snwscanf_s _snwscanf_s_l _sprintf_l "
     "_sprintf_p _sprintf_p_l _sprintf_s_l _sscanf_l _sscanf_s_l _swprintf _swprintf_c _swprintf_c_l _swprintf_l _swprintf_p "
     "_swprintf_p_l _swprintf_s_l _swscanf_l _swscanf_s_l _tempnam _ungetc_nolock _ungetwc_nolock _unlink _unlock_file "
     "_vfprintf_l _vfprintf_p _vfprintf_p_l _vfprintf_s_l _vfscanf_l _vfscanf_s_l _vfwprintf_l _vfwprintf_p _vfwprintf_p_l "
     "_vfwprintf_s_l _vfwscanf_l _vfwscanf_s_l _vprintf_l _vprintf_p _vprintf_p_l _vprintf_s_l _vscanf_l _vscanf_s_l "
     "_vscprintf _vscprintf_l _vscprintf_p _vscprintf_p_l _vscwprintf _vscwprintf_l _vscwprintf_p _vscwprintf_p_l _vsnprintf "
     "_vsnprintf_c _vsnprintf_c_l _vsnprintf_l _vsnprintf_s _vsnprintf_s_l _vsnwprintf _vsnwprintf_l _vsnwprintf_s "
     "_vsnwprintf_s_l _vsnwscanf_l _vsnwscanf_s_l _vsprintf_l _vsprintf_p _vsprintf_p_l _vsprintf_s_l _vsscanf_l _vsscanf_s_l "
     "_vswprintf _vswprintf_c _vswprintf_c_l _vswprintf_l _vswprintf_p _vswprintf_p_l _vswprintf_s_l _vswscanf_l "
     "_vswscanf_s_l _vwprintf_l _vwprintf_p _vwprintf_p_l _vwprintf_s_l _vwscanf_l _vwscanf_s_l _wfdopen _wfopen _wfopen_s "
     "_wfreopen _wfreopen_s _wfsopen _wperror _wpopen _wprintf_l _wprintf_p _wprintf_p_l _wprintf_s_l _wremove _wscanf_l "
     "_wscanf_s_l _wtempnam _wtmpnam _wtmpnam_s clearerr clearerr_s fclose fcloseall fdopen feof ferror fflush fgetc fgetchar "
     "fgetpos fgets fgetwc fgetws fileno flushall fopen fopen_s fpos_t fprintf fprintf_s fputc fputchar fputs fputwc fputws "
     "fread fread_s freopen freopen_s fscanf fscanf_s fseek fsetpos ftell fwprintf fwprintf_s fwrite fwscanf fwscanf_s getc "
     "getchar gets_s getw getwc getwchar perror printf printf_s putc putchar puts putw putwc putwchar remove rename rewind "
     "rmtmp scanf scanf_s setbuf setvbuf snprintf sprintf sprintf_s sscanf sscanf_s stderr stdin stdout swprintf swprintf_s "
     "swscanf swscanf_s tempnam tmpfile tmpfile_s tmpnam tmpnam_s ungetc ungetwc unlink va_list vfprintf vfprintf_s vfscanf "
     "vfscanf_s vfwprintf vfwprintf_s vfwscanf vfwscanf_s vprintf vprintf_s vscanf vscanf_s vsnprintf vsnprintf_s vsprintf "
     "vsprintf_s vsscanf vsscanf_s vswprintf vswprintf_s vswscanf vswscanf_s vwprintf vwprintf_s vwscanf vwscanf_s wprintf "
     "wprintf_s wscanf wscanf_s "},
    };
    std::map<std::string, std::set<std::string>> out;
    for (const auto& [header, list] : lists)
    {
      std::string_view rest(list);
      while (!rest.empty())
      {
        size_t space = rest.find(' ');
        if (space != 0)
          out[header].insert(std::string(rest.substr(0, space)));
        rest = space == std::string_view::npos ? std::string_view() : rest.substr(space + 1);
      }
    }
    return out;
  }();
  return names;
}

