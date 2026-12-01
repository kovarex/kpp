// SourceEdits.inl: overrides/source-edits.txt, hand edits of the C++ the converter reads.
// Part of convert.cpp, included after its anonymous namespace.

// The list's edits: each an `@ FILE: why` line (FILE as Factorio's repository names it: the input
// whose path ends with it), then the old text's lines, each after `- `, and the new text's, each after
// `+ ` (a lone `-` or `+` is an empty line). Every occurrence of the old text in FILE becomes the new
// text, before the configuration and the front end read it, on every platform and configuration
// alike. An edit whose file is not an input of this conversion is skipped (a conversion of a part of
// the game: convert.cmd's CommonUtil, Agui and Util); one whose old text the file does not have is
// an error, so that an edit that went stale with Factorio's source is seen. Used where the game's
// code differs between Windows and Linux by more than the converter can merge, and the edit is what
// kpp decided: kpp's strings are UTF-8 on every platform, wide only at the Windows API's boundaries (kovarex, 2026-11-05;
// design.md 12, "One spelling on every platform").
std::string applyConvertSourceEdits(const std::filesystem::path& overridesDir, const std::vector<std::filesystem::path>& paths,
                                    const std::vector<std::string*>& texts)
{
  std::string list;
  std::filesystem::path listPath = overridesDir / "source-edits.txt";
  std::error_code ec;
  if (overridesDir.empty() || !std::filesystem::exists(listPath, ec) || !readFile(listPath, list))
    return std::string();
  struct SourceEdit
  {
    std::string file, why;
    std::string from, to;
    bool hasFrom = false, hasTo = false;
    int line = 0;
  };
  std::vector<SourceEdit> edits;
  std::string errors;
  auto error = [&](int line, const std::string& what)
  { errors += listPath.generic_string() + ":" + std::to_string(line) + ": " + what + "\n"; };
  int lineNumber = 0;
  for (size_t at = 0; at < list.size();)
  {
    size_t end = list.find('\n', at);
    if (end == std::string::npos)
      end = list.size();
    std::string line = list.substr(at, end - at);
    at = end + 1;
    ++lineNumber;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty() || line[0] == '#')
      continue;
    if (line[0] == '@')
    {
      size_t colon = line.find(": ");
      if (line.size() < 3 || line[1] != ' ' || colon == std::string::npos)
      {
        error(lineNumber, "`" + line + "` is not `@ FILE: why`");
        continue;
      }
      edits.push_back({line.substr(2, colon - 2), line.substr(colon + 2)});
      edits.back().line = lineNumber;
      continue;
    }
    if ((line[0] != '-' && line[0] != '+') || (line.size() > 1 && line[1] != ' ') || edits.empty())
    {
      error(lineNumber, "`" + line + "` is not `- old line` or `+ new line` after an `@ FILE: why` line");
      continue;
    }
    SourceEdit& e = edits.back();
    std::string text = line.size() > 1 ? line.substr(2) : std::string();
    if (line[0] == '-')
    {
      if (e.hasTo)
      {
        error(lineNumber, "an old line after the new ones (an edit is its `-` lines, then its `+` lines)");
        continue;
      }
      e.from += (e.hasFrom ? "\n" : "") + text;
      e.hasFrom = true;
    }
    else
    {
      e.to += (e.hasTo ? "\n" : "") + text;
      e.hasTo = true;
    }
  }
  for (const SourceEdit& e : edits)
    if (!e.hasFrom)
      error(e.line, "the edit of " + e.file + " has no old text");
  if (!errors.empty())
    return errors;
  auto lower = [](std::string s)
  {
    for (char& c : s)
      c = char(std::tolower((unsigned char)c));
    return s;
  };
  // An edit's file is the input whose path ends with it (the conversions of convert.cmd's kpp\ give
  // no --convert-base).
  std::vector<std::string> inputPaths;
  for (const std::filesystem::path& path : paths)
    inputPaths.push_back(lower("/" + std::filesystem::absolute(path, ec).lexically_normal().generic_string()));
  for (const SourceEdit& e : edits)
  {
    std::string suffix = lower("/" + e.file);
    size_t input = 0;
    while (input < inputPaths.size() && !(inputPaths[input].size() >= suffix.size() &&
                                          inputPaths[input].compare(inputPaths[input].size() - suffix.size(), suffix.size(), suffix) == 0))
      ++input;
    if (input == inputPaths.size())
      continue;
    std::string& text = *texts[input];
    // In the file's own line endings.
    bool crlf = text.find("\r\n") != std::string::npos;
    auto lineEndings = [&](std::string s)
    {
      if (!crlf)
        return s;
      std::string out;
      for (char c : s)
      {
        if (c == '\n')
          out += '\r';
        out += c;
      }
      return out;
    };
    std::string from = lineEndings(e.from), to = lineEndings(e.to);
    size_t count = 0;
    for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
    {
      text.replace(at, from.size(), to);
      ++count;
    }
    if (count == 0)
      error(e.line, e.file + " does not have the edit's old text (" + e.why + "): its source changed, the edit is to be written again");
  }
  return errors;
}

// The list's headers written in place (overrides/in-place-includes.txt): each line `FILE: HEADER`, both as
// Factorio's repository names them, says that FILE includes HEADER as its own code, which the header's text makes
// with FILE's macros where FILE includes it: each line of FILE that includes HEADER's file name, outside block
// comments, becomes HEADER's text, between two comment lines that name it, as the preprocessor reads it, before
// the configuration and the front end read FILE (after its source edits). No file includes HEADER then, so it is
// converted only as each includer's code, and on its own not at all (a header no file includes is left out, and
// so is such a header given alone: convertInPlaceOnly). imgui's stb headers: stb_textedit.h, which
// imgui_internal.h includes in its namespace ImGuiStb (its declarations, with `#define STB_TEXTEDIT_STRING
// ImGuiTextEditState`) and imgui.cpp again with its implementation and the functions and macros that
// implementation calls; stb_truetype.h, which imgui_draw.cpp includes with its implementation, static to that
// file (STBTT_STATIC), allocating through imgui (`#define STBTT_malloc(x,u) ((void)(u), ImGui::MemAlloc(x))`). A
// template's header, which its includer includes again with other macros each time, is its text each time, as C
// reads it: SDL3's yuv_rgb_std.c defines RGB_FORMAT and STD_FUNCTION_NAME and includes yuv_rgb_std_func.h, 19
// times, and SDL_x11dyn.c and SDL_x11dyn.h define SDL_X11_SYM and include the X macros' SDL_x11sym.h. FILE is the
// input whose path ends with it (an entry whose FILE is no input of this conversion is skipped, as a source
// edit's is); HEADER is the input whose path ends with it, its text after its own source edits, else the file at
// that path below the conversion's base (--convert-base): fontstash's stb_truetype.h, beside no imgui file. (A
// header that has headers of its own written in place has them in its text where its entries come before those
// that take it in.) A HEADER found nowhere, or a FILE with no line that includes it, is an error.
std::string applyConvertInPlaceIncludes(const std::filesystem::path& overridesDir, const std::filesystem::path& convertBase,
                                        const std::vector<std::filesystem::path>& paths, const std::vector<std::string*>& texts)
{
  convertInPlaceHeaders.clear();
  convertInPlaceOnly.clear();
  std::string list;
  std::filesystem::path listPath = overridesDir / "in-place-includes.txt";
  std::error_code ec;
  if (overridesDir.empty() || !std::filesystem::exists(listPath, ec) || !readFile(listPath, list))
    return std::string();
  std::string errors;
  auto error = [&](int line, const std::string& what)
  { errors += listPath.generic_string() + ":" + std::to_string(line) + ": " + what + "\n"; };
  auto lower = [](std::string s)
  {
    for (char& c : s)
      c = char(std::tolower((unsigned char)c));
    return s;
  };
  std::vector<std::string> inputPaths;
  for (const std::filesystem::path& path : paths)
    inputPaths.push_back(lower("/" + std::filesystem::absolute(path, ec).lexically_normal().generic_string()));
  auto inputEndingWith = [&](const std::string& file)
  {
    std::string suffix = lower("/" + file);
    for (size_t k = 0; k < inputPaths.size(); ++k)
      if (inputPaths[k].size() >= suffix.size() && inputPaths[k].compare(inputPaths[k].size() - suffix.size(), suffix.size(), suffix) == 0)
        return k;
    return SIZE_MAX;
  };
  // The lines of a text that include a file name (`#include "stb_textedit.h"`, `#  include <stb_truetype.h>`), by
  // where each starts and ends; not one in a block comment, which C does not read (yuv_rgb_sse.c's functions that SDL
  // does not build, `/* SDL doesn't use these atm ...`, 18 of its includes of yuv_rgb_sse_func.h).
  auto includeLines = [](const std::string& text, const std::string& name)
  {
    std::vector<std::pair<size_t, size_t>> includes;
    bool inComment = false; // (whether a block comment is open where the line starts, as preprocessText reads it)
    for (size_t lineStart = 0; lineStart < text.size();)
    {
      size_t lineEnd = logicalLineEnd(text, lineStart, inComment);
      bool commentAtStart = inComment;
      inComment = blockCommentOpenAfter(std::string_view(text).substr(lineStart, lineEnd - lineStart), inComment);
      size_t k = text.find_first_not_of(" \t", lineStart);
      if (!commentAtStart && k < lineEnd && text[k] == '#')
      {
        k = text.find_first_not_of(" \t", k + 1);
        if (k != std::string::npos && text.compare(k, 7, "include") == 0)
        {
          size_t open = text.find_first_not_of(" \t", k + 7);
          if (open < lineEnd && (text[open] == '"' || text[open] == '<'))
          {
            size_t close = text.find(text[open] == '<' ? '>' : '"', open + 1);
            std::string included = text.substr(open + 1, close - open - 1);
            if (close < lineEnd && std::filesystem::path(included).filename().generic_string() == name)
              includes.push_back({lineStart, lineEnd > lineStart && text[lineEnd - 1] == '\r' ? lineEnd - 1 : lineEnd});
          }
        }
      }
      lineStart = lineEnd + 1;
    }
    return includes;
  };
  std::set<size_t> placedInputs; // (the headers written in place that are inputs)
  int lineNumber = 0;
  for (size_t at = 0; at < list.size();)
  {
    size_t end = list.find('\n', at);
    if (end == std::string::npos)
      end = list.size();
    std::string line = list.substr(at, end - at);
    at = end + 1;
    ++lineNumber;
    size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
    if (a == std::string::npos || line[a] == '#')
      continue;
    line = line.substr(a, b - a + 1);
    size_t colon = line.find(": ");
    if (colon == std::string::npos || colon == 0 || colon + 2 >= line.size())
    {
      error(lineNumber, "`" + line + "` is not `FILE: HEADER`");
      continue;
    }
    std::string file = line.substr(0, colon), headerPath = line.substr(colon + 2);
    size_t includer = inputEndingWith(file);
    if (includer == SIZE_MAX)
      continue;
    std::string header;
    if (size_t input = inputEndingWith(headerPath); input != SIZE_MAX)
    {
      header = *texts[input];
      placedInputs.insert(input);
    }
    else if (convertBase.empty() || !readFile(convertBase / headerPath, header))
    {
      error(lineNumber, headerPath + " is no input of this conversion and no file below its base (--convert-base)");
      continue;
    }
    std::string& text = *texts[includer];
    std::string name = std::filesystem::path(headerPath).filename().generic_string();
    std::vector<std::pair<size_t, size_t>> includes = includeLines(text, name);
    if (includes.empty())
    {
      error(lineNumber, file + " has no line that includes " + name);
      continue;
    }
    // In the includer's line endings, ending with one.
    bool crlf = text.find("\r\n") != std::string::npos;
    std::string body;
    for (size_t k = 0; k < header.size(); ++k)
      if (header[k] != '\r' || k + 1 >= header.size() || header[k + 1] != '\n')
      {
        if (header[k] == '\n' && crlf)
          body += '\r';
        body += header[k];
      }
    if (!body.empty() && body.back() != '\n')
      body += crlf ? "\r\n" : "\n";
    std::string lineEnd = crlf ? "\r\n" : "\n";
    std::string placed = "// " + name + ", written here as the preprocessor reads it (in-place-includes.txt)" + lineEnd + body +
                         "// (the end of " + name + ")";
    for (size_t k = includes.size(); k-- > 0;) // (from the last, so that the lines before keep their places)
      text.replace(includes[k].first, includes[k].second - includes[k].first, placed);
    convertInPlaceHeaders[pathKeyOf(paths[includer])].insert(name);
  }
  // A header written in place that no input includes now is its includers' code only: alone, it has none of the macros
  // they give it (yuv_rgb_sse_func.h, without RGB_FORMAT, reaches its `#error PACK_PIXEL unimplemented`, and its function
  // is named SSE_FUNCTION_NAME). Its text goes, so that nothing parses it alone, and the conversion leaves it out, where
  // it is given alone too (convertInPlaceOnly).
  for (size_t input : placedInputs)
  {
    std::string name = paths[input].filename().generic_string();
    bool included = false;
    for (size_t k = 0; k < texts.size() && !included; ++k)
      included = k != input && !includeLines(*texts[k], name).empty();
    if (included)
      continue;
    texts[input]->clear();
    convertInPlaceOnly.insert(pathKeyOf(paths[input]));
  }
  return errors;
}

// C11's keyword _Static_assert, as C23 and C++ spell it, static_assert, which kpp has: in a C library's texts before
// anything reads them, so that one at file scope is a declaration and a macro's is one where it is used (SDL_stdinc.h's
// SDL_COMPILE_TIME_ASSERT is `_Static_assert(x, #x)` for C11, which SDL_copyp asserts with). Not in a comment, a string
// or a character constant. Returns how many it spelled so.
int spellCStaticAsserts(std::string& text)
{
  static const std::string keyword = "_Static_assert";
  int count = 0;
  for (size_t i = 0; i < text.size();)
  {
    char c = text[i];
    if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
    {
      size_t end = text[i + 1] == '/' ? text.find('\n', i) : text.find("*/", i + 2);
      i = end == std::string::npos ? text.size() : end + (text[i + 1] == '/' ? 0 : 2);
      continue;
    }
    if (c == '"' || c == '\'')
    {
      size_t j = i + 1;
      while (j < text.size() && text[j] != c && text[j] != '\n')
        j += text[j] == '\\' ? 2 : 1;
      i = j + 1;
      continue;
    }
    if (!(isalpha((unsigned char)c) || c == '_'))
    {
      ++i;
      continue;
    }
    size_t j = i;
    while (j < text.size() && (isalnum((unsigned char)text[j]) || text[j] == '_'))
      ++j;
    if (j - i == keyword.size() && text.compare(i, keyword.size(), keyword) == 0)
    {
      text.replace(i, keyword.size(), "static_assert");
      ++count;
      j = i + 13;
    }
    i = j;
  }
  return count;
}

// C: a library's function-like macros whose expansion defines one function or several (SDL_egl_c.h's
// `#define SDL_EGL_CreateContext_impl(BACKEND) SDL_GLContext BACKEND##_GLES_CreateContext(SDL_VideoDevice *_this,
// SDL_Window *window) { return SDL_EGL_CreateContext(_this, window->internal->egl_surface); }`), written out where the
// library uses them, as C expands them there, before anything reads its texts, so that the conversion converts the
// functions as the code they are: a driver's struct read through the core's pointer is cast to the driver's, as in the
// driver's own functions (`((kmsdrm_SDL_WindowData *)window->internal)->egl_surface`), and a void* given to an object
// pointer is cast. Until 2026-12-01 the conversion wrote such a use as the expansion's text, unconverted
// ("SDL_WindowData is only declared (no definition in the program): it has no member 'egl_surface'"). A use is a line
// at file scope (outside every brace but an `extern "C"` block's) that is the macro's name, its arguments and an
// optional `;`. A macro that the library defines otherwise somewhere too, whose definition at a use this does not
// know, stays as it was, and so does one whose body is a statement (`do { ... } while (0)`). The expansion is one line,
// as the macro's body is, and the use's line breaks follow it. Returns how many uses it wrote out.
int writeOutCFunctionMacros(const std::vector<std::string*>& texts)
{
  struct Definition
  {
    std::vector<std::string> params; // (`...` last for a variadic macro)
    std::string body;                // its text, each run of spaces outside literals and comments one space
  };
  // A directive's logical line from offset at (its `#`): its text with continuations joined, a `//` comment a space and
  // a block comment kept on the line (its line breaks spaces), and where it ends (the offset of its last line's newline,
  // or the text's end).
  auto logicalLine = [](const std::string& text, size_t at, size_t& end)
  {
    std::string out;
    size_t i = at;
    while (i < text.size() && text[i] != '\n')
    {
      size_t newline = text[i] != '\\' ? 0 : text.compare(i + 1, 1, "\n") == 0 ? 2 : text.compare(i + 1, 2, "\r\n") == 0 ? 3 : 0;
      if (newline)
      {
        i += newline;
        out += ' ';
        continue;
      }
      if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*')
      {
        size_t close = text.find("*/", i + 2);
        for (size_t stop = close == std::string::npos ? text.size() : close + 2; i < stop; ++i)
          if (text[i] == '\\' && text.compare(i + 1, 1, "\n") == 0)
            ++i;
          else if (text[i] == '\\' && text.compare(i + 1, 2, "\r\n") == 0)
            i += 2;
          else
            out += text[i] == '\n' || text[i] == '\r' || text[i] == '\t' ? ' ' : text[i];
        continue;
      }
      if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/')
      {
        while (i < text.size() && text[i] != '\n')
          i += text[i] != '\\' ? 1 : text.compare(i + 1, 1, "\n") == 0 ? 2 : text.compare(i + 1, 2, "\r\n") == 0 ? 3 : 1;
        break;
      }
      if (text[i] == '"' || text[i] == '\'')
      {
        size_t j = i + 1;
        while (j < text.size() && text[j] != text[i] && text[j] != '\n')
          j += text[j] == '\\' ? 2 : 1;
        out += text.substr(i, std::min(j + 1, text.size()) - i);
        i = j + 1;
        continue;
      }
      out += text[i] == '\r' || text[i] == '\t' ? ' ' : text[i];
      ++i;
    }
    end = std::min(i, text.size());
    return out;
  };
  // The extent of the literal or block comment at offset i of s (its last character's offset), or i.
  auto literalEnd = [](const std::string& s, size_t i)
  {
    if (s[i] == '"' || s[i] == '\'')
    {
      size_t j = i + 1;
      while (j < s.size() && s[j] != s[i])
        j += s[j] == '\\' ? 2 : 1;
      return std::min(j, s.size() - 1);
    }
    if (s.compare(i, 2, "/*") == 0)
    {
      size_t close = s.find("*/", i + 2);
      return close == std::string::npos ? s.size() - 1 : close + 1;
    }
    return i;
  };
  // s with its block comments a space each.
  auto withoutComments = [&](const std::string& s)
  {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
      size_t end = literalEnd(s, i);
      if (s.compare(i, 2, "/*") == 0)
        out += ' ';
      else
        out.append(s, i, end - i + 1);
      i = end;
    }
    return out;
  };
  // s with each run of spaces outside its literals and comments one space, and none at either end.
  auto collapsed = [&](const std::string& s)
  {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
      if (s[i] == ' ')
      {
        if (!out.empty() && out.back() != ' ')
          out += ' ';
        continue;
      }
      size_t end = literalEnd(s, i);
      out.append(s, i, end - i + 1);
      i = end;
    }
    while (!out.empty() && out.back() == ' ')
      out.pop_back();
    return out;
  };
  // Whether the `{` at offset brace opens an `extern "C"` block, whose declarations are at file scope.
  auto opensExternC = [](const std::string& text, size_t brace)
  {
    size_t end = brace == 0 ? std::string::npos : text.find_last_not_of(" \t\r\n", brace - 1);
    if (end == std::string::npos || end < 2 || text.compare(end - 2, 3, "\"C\"") != 0)
      return false;
    size_t word = end < 3 ? std::string::npos : text.find_last_not_of(" \t\r\n", end - 3);
    return word != std::string::npos && word >= 5 && text.compare(word - 5, 6, "extern") == 0;
  };
  // Calls fn(offset of a line's first token, whether it starts a directive, whether it is at file scope) for each line
  // outside comments and literals, and skips a directive's lines. File scope is outside every brace but an `extern "C"`
  // block's (the braces of #if branches counted as they are written: an unbalanced pair makes the rest of the file look
  // inside one, and its uses stay as they were).
  auto eachLine = [&](const std::string& text, auto fn)
  {
    bool lineStart = true;
    std::vector<bool> braces; // the open braces, each whether it opens an extern "C" block
    size_t depth = 0;         // those that do not
    for (size_t i = 0; i < text.size();)
    {
      char c = text[i];
      if (c == '\n')
      {
        lineStart = true;
        ++i;
        continue;
      }
      if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
      {
        ++i;
        continue;
      }
      if (c == '/' && i + 1 < text.size() && text[i + 1] == '*')
      {
        size_t close = text.find("*/", i + 2);
        i = close == std::string::npos ? text.size() : close + 2;
        continue;
      }
      if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
      {
        while (i < text.size() && text[i] != '\n')
          ++i;
        continue;
      }
      if (lineStart && c == '#')
      {
        size_t end = i;
        fn(i, true, depth == 0);
        logicalLine(text, i, end);
        i = end;
        continue;
      }
      if (c == '"' || c == '\'')
      {
        size_t j = i + 1;
        while (j < text.size() && text[j] != c && text[j] != '\n')
          j += text[j] == '\\' ? 2 : 1;
        i = j < text.size() && text[j] == '\n' ? j : j + 1; // (an unclosed one ends at its line's end)
        lineStart = false;
        continue;
      }
      if (lineStart)
      {
        lineStart = false;
        size_t next = fn(i, false, depth == 0);
        if (next > i)
        {
          i = next;
          continue;
        }
      }
      if (c == '{')
      {
        braces.push_back(opensExternC(text, i));
        depth += braces.back() ? 0 : 1;
      }
      else if (c == '}' && !braces.empty())
      {
        depth -= braces.back() ? 0 : 1;
        braces.pop_back();
      }
      ++i;
    }
  };
  auto identifierAt = [](const std::string& text, size_t at)
  {
    size_t end = at;
    if (at < text.size() && (isalpha((unsigned char)text[at]) || text[at] == '_'))
      while (end < text.size() && isIdentChar(text[end]))
        ++end;
    return text.substr(at, end - at);
  };
  // The library's function-like macros by name, each distinct definition of a name once.
  std::map<std::string, std::vector<Definition>> definitions;
  for (const std::string* text : texts)
    eachLine(*text, [&](size_t at, bool directive, bool) -> size_t
    {
      if (!directive)
        return at;
      size_t end = at;
      std::string line = logicalLine(*text, at, end);
      size_t k = line.find_first_not_of(' ', 1);
      if (k == std::string::npos || line.compare(k, 6, "define") != 0 || k + 6 >= line.size() || line[k + 6] != ' ')
        return at;
      k = line.find_first_not_of(' ', k + 6);
      std::string name = k == std::string::npos ? std::string() : identifierAt(line, k);
      if (name.empty() || k + name.size() >= line.size() || line[k + name.size()] != '(')
        return at;
      size_t close = line.find(')', k + name.size());
      if (close == std::string::npos)
        return at;
      Definition d;
      std::string list = line.substr(k + name.size() + 1, close - k - name.size() - 1);
      for (size_t from = 0; from <= list.size();)
      {
        size_t comma = std::min(list.find(',', from), list.size());
        std::string param = collapsed(list.substr(from, comma - from));
        if (!param.empty() && param[0] == ' ')
          param.erase(0, 1);
        if (!param.empty())
          d.params.push_back(param);
        from = comma + 1;
      }
      d.body = collapsed(line.substr(close + 1));
      if (!d.body.empty() && d.body[0] == ' ')
        d.body.erase(0, 1);
      std::vector<Definition>& of = definitions[name];
      auto same = [&](const Definition& e) { return e.params == d.params && e.body == d.body; };
      if (std::none_of(of.begin(), of.end(), same))
        of.push_back(std::move(d));
      return at;
    });
  // Those whose body defines functions: words before a name, its parameters and its braces, first (`static int
  // NAME##_count(Window *window) { ... }`), and a `}` last; not a statement's (`if (x) { ... }`).
  static const std::set<std::string> statementWords = {"if", "else", "for", "while", "do", "switch", "return", "case", "default",
                                                       "goto", "break", "continue", "sizeof"};
  auto definesFunctions = [&](const Definition& d)
  {
    std::string b = collapsed(withoutComments(d.body));
    if (b.empty() || b.back() != '}' || statementWords.count(identifierAt(b, 0)) || identifierAt(b, 0).empty())
      return false;
    if (b.find("__VA_OPT__") != std::string::npos)
      return false; // (C23's, not read here)
    for (const std::string& p : d.params)
      if (p != "..." && !std::all_of(p.begin(), p.end(), [](char c) { return isIdentChar(c); }))
        return false; // (GNU's named variadic parameter, `args...`: not read here)
    size_t brace = b.find('{');
    size_t before = brace == std::string::npos || brace == 0 ? std::string::npos : b.find_last_not_of(' ', brace - 1);
    if (before == std::string::npos || b[before] != ')' || b.find_first_of(";=", 0) < brace)
      return false;
    int depth = 0;
    size_t open = before;
    for (; open != std::string::npos; --open)
    {
      depth += b[open] == ')' ? 1 : b[open] == '(' ? -1 : 0;
      if (depth == 0 || open == 0)
        break;
    }
    if (depth != 0 || open == 0)
      return false;
    size_t nameEnd = b.find_last_not_of(' ', open - 1);
    return nameEnd != std::string::npos && isIdentChar(b[nameEnd]);
  };
  std::map<std::string, const Definition*> functionMacros;
  for (const auto& [name, of] : definitions)
    if (of.size() == 1 && definesFunctions(of[0]))
      functionMacros[name] = &of[0];
  if (functionMacros.empty())
    return 0;
  // C's replacement of a use: each parameter the argument's text, its spelling as a string after `#`, and `##` pasting
  // the tokens either side of it. The body's comments are kept where they are, as the conversion keeps the comments of a
  // macro's expansion, but beside `##` and after `#`, where they are spaces those operators skip.
  auto expand = [&](const Definition& d, const std::vector<std::string>& args)
  {
    struct Piece
    {
      std::string text;
      bool spaceBefore = false;
    };
    std::vector<Piece> tokens;
    const std::string& b = d.body;
    for (size_t i = 0; i < b.size();)
    {
      bool space = false;
      while (i < b.size() && b[i] == ' ')
      {
        space = true;
        ++i;
      }
      if (i >= b.size())
        break;
      size_t end = i + 1;
      if (isIdentChar(b[i]))
        while (end < b.size() && isIdentChar(b[end]))
          ++end;
      else if (b[i] == '"' || b[i] == '\'')
      {
        while (end < b.size() && b[end] != b[i])
          end += b[end] == '\\' ? 2 : 1;
        end = std::min(end + 1, b.size());
      }
      else if (b[i] == '#' && i + 1 < b.size() && b[i + 1] == '#')
        end = i + 2;
      else if (b.compare(i, 2, "/*") == 0)
        end = literalEnd(b, i) + 1;
      tokens.push_back({b.substr(i, end - i), space});
      i = end;
    }
    auto comment = [](const Piece& t) { return t.text.compare(0, 2, "/*") == 0; };
    std::vector<Piece> kept;
    for (size_t k = 0; k < tokens.size(); ++k)
    {
      size_t next = k;
      while (next < tokens.size() && comment(tokens[next]))
        ++next;
      bool beforePaste = next < tokens.size() && tokens[next].text == "##";
      bool afterOperator = !kept.empty() && (kept.back().text == "##" || kept.back().text == "#");
      if (!comment(tokens[k]) || (!beforePaste && !afterOperator))
        kept.push_back(std::move(tokens[k]));
    }
    tokens = std::move(kept);
    auto argumentOf = [&](const std::string& name) -> const std::string*
    {
      for (size_t p = 0; p < d.params.size(); ++p)
        if (d.params[p] == name || (name == "__VA_ARGS__" && d.params[p] == "..."))
          return p < args.size() ? &args[p] : nullptr;
      return nullptr;
    };
    std::string out;
    bool paste = false;
    for (size_t k = 0; k < tokens.size(); ++k)
    {
      const Piece& t = tokens[k];
      if (t.text == "##")
      {
        paste = true;
        continue;
      }
      std::string piece = t.text;
      if (t.text == "#" && k + 1 < tokens.size())
        if (const std::string* argument = argumentOf(tokens[k + 1].text))
        {
          piece = "\"";
          for (char c : *argument)
            piece += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
          piece += "\"";
          ++k;
        }
      if (const std::string* argument = argumentOf(t.text); argument && piece == t.text)
        piece = *argument;
      if (!paste && t.spaceBefore && !out.empty())
        out += ' ';
      out += piece;
      paste = false;
    }
    return out;
  };
  int written = 0;
  for (std::string* text : texts)
  {
    std::vector<std::pair<std::pair<size_t, size_t>, std::string>> uses; // [begin, end) of each, its replacement
    eachLine(*text, [&](size_t at, bool directive, bool fileScope) -> size_t
    {
      if (directive || !fileScope)
        return at;
      std::string name = identifierAt(*text, at);
      auto macro = functionMacros.find(name);
      if (macro == functionMacros.end())
        return at;
      size_t open = text->find_first_not_of(" \t\r\n", at + name.size());
      if (open == std::string::npos || (*text)[open] != '(')
        return at;
      // the arguments, to the `)` that closes the use
      std::vector<std::string> args;
      std::string arg;
      int depth = 0;
      size_t i = open;
      for (; i < text->size(); ++i)
      {
        char c = (*text)[i];
        if (c == '"' || c == '\'')
        {
          size_t j = i + 1;
          while (j < text->size() && (*text)[j] != c && (*text)[j] != '\n')
            j += (*text)[j] == '\\' ? 2 : 1;
          arg += text->substr(i, std::min(j + 1, text->size()) - i);
          i = j;
          continue;
        }
        if (c == '/' && i + 1 < text->size() && ((*text)[i + 1] == '*' || (*text)[i + 1] == '/'))
        {
          // (a comment is a space; the loop steps past its last character)
          size_t close = (*text)[i + 1] == '*' ? text->find("*/", i + 2) : text->find('\n', i);
          i = close == std::string::npos ? text->size() : (*text)[i + 1] == '*' ? close + 1 : close - 1;
          arg += ' ';
          continue;
        }
        if (c == '(' && depth++ == 0)
          continue;
        if (c == ')' && --depth == 0)
          break;
        if (c == ',' && depth == 1)
        {
          args.push_back(arg);
          arg.clear();
          continue;
        }
        arg += c == '\n' || c == '\r' || c == '\t' ? ' ' : c;
      }
      if (i >= text->size())
        return at;
      args.push_back(arg);
      bool variadic = !macro->second->params.empty() && macro->second->params.back() == "...";
      if (variadic && args.size() >= macro->second->params.size())
      {
        // (the variadic arguments are one, `__VA_ARGS__`, with the commas and spaces between them)
        size_t fixed = macro->second->params.size() - 1;
        std::string rest;
        for (size_t a = fixed; a < args.size(); ++a)
          rest += (a > fixed ? "," : "") + args[a];
        args.resize(fixed);
        args.push_back(rest);
      }
      for (std::string& a : args)
        a = collapsed(a); // (each run of spaces one, none at either end, as `#` spells it)
      if (args.size() == 1 && args[0].empty() && macro->second->params.empty())
        args.clear();
      if (args.size() != macro->second->params.size())
        return at;
      // (alone on its line: an optional `;`, then a comment or the line's end)
      size_t after = text->find_first_not_of(" \t\r", i + 1);
      if (after != std::string::npos && (*text)[after] == ';')
        after = text->find_first_not_of(" \t\r", after + 1);
      bool ends = after == std::string::npos || (*text)[after] == '\n';
      if (!ends && text->compare(after, 2, "//") != 0 && text->compare(after, 2, "/*") != 0)
        return at;
      size_t lines = std::count(text->begin() + at, text->begin() + i + 1, '\n');
      uses.push_back({{at, i + 1}, expand(*macro->second, args) + std::string(lines, '\n')});
      return i + 1;
    });
    for (auto it = uses.rbegin(); it != uses.rend(); ++it)
      text->replace(it->first.first, it->first.second - it->first.first, it->second);
    written += int(uses.size());
  }
  return written;
}
